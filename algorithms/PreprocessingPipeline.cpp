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

#include "PreprocessingPipeline.h"
#include "ImageOperations.h"
#include "StackingAlgorithm.h"
#include "CalibrationAlgorithm.h"
#include "DebayerAlgorithm.h"
#include "RegisterAlgorithm.h"
#include "StarFindingAlgorithm.h"
#include "BackgroundExtractionAlgorithm.h"
#include "algorithms/AlignAlgorithm.h"
#include "algorithms/PlatesolveAlgorithm.h"
#include "algorithms/Warping.h"
#include "core/Logger.h"
#include "core/TempDirectory.h"
#include "core/StageCache.h"
#include "core/Preferences.h"
#include "core/MathUtils.h"
#include "core/GrayscaleImage.h"
#include "core/RGBImage.h"
#include "core/ImageBatch.h"
#include "StarFinder.h"
#include <QFileInfo>
#include <QDir>
#include <QFile>
#include <QElapsedTimer>
#include <limits>
#include "ConstellationMatcher.h"
#include <algorithm>
#include <set>
#include <cmath>
#include <sstream>

namespace blastro {



static GrayscaleImagePtr getRegistrationChannel(const ImageVariant& img) {
    if (std::holds_alternative<GrayscaleImagePtr>(img)) {
        return std::get<GrayscaleImagePtr>(img);
    } else if (std::holds_alternative<RGBImagePtr>(img)) {
        return std::get<RGBImagePtr>(img)->g();
    }
    return nullptr;
}


std::function<bool()> PreprocessingPipeline::s_cancelCallback = nullptr;

bool PreprocessingPipeline::isCancelled() {
    if (s_cancelCallback) {
        return s_cancelCallback();
    }
    return false;
}

static std::vector<std::string> splitString(const std::string& str, char delim) {
    std::vector<std::string> tokens;
    std::stringstream ss(str);
    std::string token;
    while (std::getline(ss, token, delim)) {
        if (!token.empty()) {
            tokens.push_back(token);
        }
    }
    return tokens;
}

std::vector<PreprocessingGroup> PreprocessingPipeline::groupFiles(
    const std::vector<std::string>& biasPaths,
    const std::vector<std::string>& darkPaths,
    const std::vector<std::string>& flatPaths,
    const std::vector<std::string>& lightPaths,
    double expTolerance
) {
    std::vector<PreprocessingGroup> groups;

    auto addFileToGroup = [&](const std::string& filepath, const std::string& defaultType) {
        FitsHeaderInfo info;
        if (!ImageReader::readHeaderInfoAuto(filepath, info)) {
            info.width = 0;
            info.height = 0;
            info.exposureTime = 0.0;
            info.filter = "None";
            info.imageType = defaultType;
            info.isMaster = false;
            info.binningX = 1;
            info.binningY = 1;
            info.gain = 0.0;
            info.hasGain = false;
        }
        if (info.imageType.empty()) info.imageType = defaultType;

        bool found = false;
        for (auto& g : groups) {
            // Never merge pre-built master frames together; each master stays its own group.
            if (g.isMaster || info.isMaster) continue;
            if (g.type == info.imageType &&
                g.isMaster == info.isMaster &&
                g.binningX == info.binningX &&
                g.binningY == info.binningY &&
                g.width == info.width &&
                g.height == info.height &&
                g.hasGain == info.hasGain &&
                (!g.hasGain || std::abs(g.gain - info.gain) < 1e-4)) 
            {
                if (g.type == "Bias") {
                    found = true;
                } else if (g.type == "Dark") {
                    if (std::abs(g.exposure - info.exposureTime) <= expTolerance) {
                        found = true;
                    }
                } else if (g.type == "Flat") {
                    if (g.filter == info.filter) {
                        found = true;
                    }
                } else if (g.type == "Light") {
                    if (g.filter == info.filter && std::abs(g.exposure - info.exposureTime) <= expTolerance) {
                        found = true;
                    }
                }

                if (found) {
                    g.filepaths.push_back(filepath);
                    break;
                }
            }
        }

        if (!found) {
            PreprocessingGroup newGroup;
            newGroup.type = info.imageType;
            newGroup.isMaster = info.isMaster;
            newGroup.exposure = info.exposureTime;
            newGroup.filter = info.filter;
            newGroup.binningX = info.binningX;
            newGroup.binningY = info.binningY;
            newGroup.width = info.width;
            newGroup.height = info.height;
            newGroup.gain = info.gain;
            newGroup.hasGain = info.hasGain;
            newGroup.filepaths.push_back(filepath);
            groups.push_back(newGroup);
        }
    };

    for (const auto& p : biasPaths) addFileToGroup(p, "Bias");
    for (const auto& p : darkPaths) addFileToGroup(p, "Dark");
    for (const auto& p : flatPaths) addFileToGroup(p, "Flat");
    for (const auto& p : lightPaths) addFileToGroup(p, "Light");

    return groups;
}


void PreprocessingPipeline::execute(WorkspaceRegistry& workspace, 
                                     const std::map<std::string, std::string>& config, 
                                     ProgressCallback progress) {
    struct CancelScope {
        CancelScope(std::function<bool()> cb) {
            s_cancelCallback = cb;
        }
        ~CancelScope() {
            s_cancelCallback = nullptr;
        }
    };
    CancelScope cancelScope(m_cancelCallback);

    std::string stage = config.count("stage") ? config.at("stage") : "calibrate_register";
    std::string outDir = (config.count("out_dir") && !config.at("out_dir").empty())
        ? config.at("out_dir")
        : Preferences::instance().resolveProcessDir();

    // Ensure output directory exists
    QDir dir(QString::fromStdString(outDir));
    if (!dir.exists()) {
        if (dir.mkpath(".")) {
            Logger::info("Preprocessing", QString("Created output directory: %1").arg(QString::fromStdString(outDir)));
        } else {
            Logger::error("Preprocessing", QString("Failed to create output directory: %1").arg(QString::fromStdString(outDir)));
            throw std::runtime_error("Failed to create output directory: " + outDir);
        }
    }

    double drizzleScale = config.count("drizzle_scale") ? std::stod(config.at("drizzle_scale")) : 1.0;
    double dropShrink = config.count("drop_shrink") ? std::stod(config.at("drop_shrink")) : 1.0;
    bool keepIntermediate = config.count("keep_intermediate") ? (config.at("keep_intermediate") == "true") : false;
    bool overwriteMasters = config.count("overwrite_masters") ? (config.at("overwrite_masters") == "true") : false;
    bool useCache = config.count("use_cache") ? (config.at("use_cache") == "true") : true;
    bool openCalibStacks = config.count("open_calib_stacks") ? (config.at("open_calib_stacks") == "true") : false;
    bool openLightMasters = config.count("open_light_masters") ? (config.at("open_light_masters") == "true") : true;

    auto buildBatchFromCache = [](const std::vector<CachedFrameEntry>& entries) -> ImageBatchPtr {
        std::vector<std::string> names;
        std::vector<std::string> filepaths;
        names.reserve(entries.size());
        filepaths.reserve(entries.size());
        for (const auto& e : entries) {
            names.push_back(e.name);
            filepaths.push_back(e.filepath);
        }
        auto batch = std::make_shared<ImageBatch>(
            static_cast<int>(entries.size()),
            [filepaths](int idx) -> ImageVariant {
                return ImageReader::readImageAuto(filepaths[idx]);
            },
            names,
            filepaths
        );
        for (size_t i = 0; i < entries.size(); ++i) {
            batch->setFrameSelected(static_cast<int>(i), entries[i].selected);
            batch->setFrameMetadata(static_cast<int>(i), entries[i].metadata);
        }
        return batch;
    };

    auto batchInputSignatures = [](const ImageBatchPtr& batch, bool includeRegistration) -> std::vector<std::string> {
        std::vector<std::string> sigs;
        if (!batch) return sigs;
        int n = batch->count();
        sigs.reserve(n);
        for (int i = 0; i < n; ++i) {
            std::string fp = batch->frameFilepath(i);
            std::string s = fp.empty() ? ("mem:" + batch->frameName(i)) : StageCache::fileSignature(fp);
            if (includeRegistration) {
                FrameMetadata fm = batch->frameMetadata(i);
                s += "|sel=" + std::string(batch->isFrameSelected(i) ? "1" : "0");
                s += "|reg=" + std::string(fm.registered ? "1" : "0");
                for (double v : fm.transform) {
                    s += "|" + QString::number(v, 'g', 17).toStdString();
                }
            }
            sigs.push_back(std::move(s));
        }
        return sigs;
    };

    FitsIO fits;

    std::vector<std::string> steps = getPlannedSteps(config);
    int totalSteps = steps.size();
    if (totalSteps == 0) totalSteps = 1;
    int currentStepIndex = 0;
    QElapsedTimer stepTimer;

    auto runStep = [&](Algorithm& alg, const std::map<std::string, std::string>& algConfig, std::function<void()> postOp = nullptr) {
        if (m_cancelCallback && m_cancelCallback()) {
            throw std::runtime_error("Preprocessing cancelled by user.");
        }
        if (m_stepCallback) {
            m_stepCallback(currentStepIndex, 0, 0.0, false, false, false);
        }
        stepTimer.start();
        
        try {
            alg.execute(workspace, algConfig, [this, &stepTimer, &progress, currentStepIndex, totalSteps](int pct) {
                if (m_stepCallback) {
                    m_stepCallback(currentStepIndex, pct, stepTimer.elapsed() / 1000.0, false, false, false);
                }
                if (progress) {
                    progress((currentStepIndex * 100 + pct) / totalSteps);
                }
            });
            
            if (postOp) {
                postOp();
            }

            if (m_stepCallback) {
                m_stepCallback(currentStepIndex, 100, stepTimer.elapsed() / 1000.0, true, true, false);
            }
            if (progress) {
                progress((currentStepIndex + 1) * 100 / totalSteps);
            }
            currentStepIndex++;
        } catch (...) {
            if (m_stepCallback) {
                m_stepCallback(currentStepIndex, 100, stepTimer.elapsed() / 1000.0, true, false, false);
            }
            throw;
        }

        if (m_cancelCallback && m_cancelCallback()) {
            throw std::runtime_error("Preprocessing cancelled by user.");
        }
    };

    if (stage == "calibrate_register") {
        Logger::header("Preprocessing", "Starting Calibration & Registration Stage");

        bool strictDark = config.count("strict_dark") ? (config.at("strict_dark") == "true") : false;
        double expTolerance = config.count("exp_tolerance") ? std::stod(config.at("exp_tolerance")) : 0.5;
        bool cosmeticCorrection = config.count("cosmetic_correction")
            ? (config.at("cosmetic_correction") == "true" || config.at("cosmetic_correction") == "1")
            : true;
        std::string cosmeticHotSigma = config.count("hot_sigma") ? config.at("hot_sigma") : "5.0";
        std::string cosmeticColdSigma = config.count("cold_sigma") ? config.at("cold_sigma") : "5.0";
        bool debayer = config.count("debayer") ? (config.at("debayer") == "true") : false;
        bool cfaDrizzle = config.count("cfa_drizzle") ? (config.at("cfa_drizzle") == "true") : false;
        std::string bayerPattern = config.count("bayer_pattern") ? config.at("bayer_pattern") : "RGGB";
        std::string debayerMethod = config.count("debayer_method") ? config.at("debayer_method") : "bilinear";

        std::vector<std::string> biasFiles = splitString(config.count("bias_files") ? config.at("bias_files") : "", ';');
        std::vector<std::string> darkFiles = splitString(config.count("dark_files") ? config.at("dark_files") : "", ';');
        std::vector<std::string> flatFiles = splitString(config.count("flat_files") ? config.at("flat_files") : "", ';');
        std::vector<std::string> lightFiles = splitString(config.count("light_files") ? config.at("light_files") : "", ';');

        std::vector<PreprocessingGroup> groups = groupFiles(biasFiles, darkFiles, flatFiles, lightFiles, expTolerance);

        std::string outPrefix = config.count("out_prefix") ? config.at("out_prefix") : "";
        if (!outPrefix.empty() && outPrefix.back() != '_') {
            outPrefix += "_";
        }

        // Analyze staged groups for naming compression
        bool hasMultipleBinnings = false;
        bool hasMultipleResolutions = false;
        bool hasMultipleGains = false;
        std::map<std::string, std::set<double>> filterGains;

        if (!groups.empty()) {
            int firstBinX = groups[0].binningX;
            int firstBinY = groups[0].binningY;
            int firstW = groups[0].width;
            int firstH = groups[0].height;
            std::set<double> allGains;
            
            for (const auto& g : groups) {
                if (g.binningX != firstBinX || g.binningY != firstBinY) hasMultipleBinnings = true;
                if (g.width != firstW || g.height != firstH) hasMultipleResolutions = true;
                if (g.hasGain) {
                    allGains.insert(g.gain);
                    filterGains[g.filter].insert(g.gain);
                }
            }
            hasMultipleGains = (allGains.size() > 1);
        }

        auto hasMultipleGainsForFilter = [&](const std::string& filter) -> bool {
            if (filterGains.count(filter)) {
                return filterGains[filter].size() > 1;
            }
            return false;
        };

        auto getShortNameKey = [&](const PreprocessingGroup& g, bool includeFilter, bool includeExposure) {
            std::string key = "";
            if (hasMultipleBinnings) {
                key += std::to_string(g.binningX) + "x" + std::to_string(g.binningY);
            }
            if (hasMultipleResolutions) {
                if (!key.empty()) key += "_";
                key += std::to_string(g.width) + "x" + std::to_string(g.height);
            }
            
            bool showGain = false;
            if (g.filter != "None") {
                showGain = hasMultipleGainsForFilter(g.filter);
            } else {
                showGain = hasMultipleGains;
            }
            
            if (g.hasGain && showGain) {
                if (!key.empty()) key += "_";
                key += "g" + std::to_string(static_cast<int>(g.gain));
            }
            if (includeFilter && g.filter != "None") {
                if (!key.empty()) key += "_";
                key += g.filter;
            }
            if (includeExposure) {
                if (!key.empty()) key += "_";
                if (g.exposure < 1.0) {
                    key += std::to_string(static_cast<int>(std::round(g.exposure * 1000.0))) + "ms";
                } else {
                    key += std::to_string(static_cast<int>(std::round(g.exposure))) + "s";
                }
            }
            return key;
        };

        // Find/group masters
        struct MasterDarkEntry {
            int binningX;
            int binningY;
            int width;
            int height;
            double gain;
            bool hasGain;
            double exposure;
            std::string masterName;
        };
        std::map<std::string, std::string> masterBiasNames; // key: binningX_binningY_width_height_gGain
        std::vector<MasterDarkEntry> masterDarks;
        std::map<std::string, std::string> masterFlatNames; // key: binningX_binningY_width_height_gGain_filter
        std::map<std::string, std::string> masterFilePaths; // master workspace name -> source/saved filepath for cache fingerprinting

        auto markStepCached = [&]() {
            if (m_stepCallback) {
                m_stepCallback(currentStepIndex, 100, 0.0, true, true, true);
            }
            if (progress) {
                progress((currentStepIndex + 1) * 100 / totalSteps);
            }
            currentStepIndex++;
        };

        auto findMatchingBias = [&](const PreprocessingGroup& target) -> std::string {
            std::string exactKey = std::to_string(target.binningX) + "_" + std::to_string(target.binningY) + "_" +
                                   std::to_string(target.width) + "_" + std::to_string(target.height) +
                                   "_g" + std::to_string(static_cast<int>(target.gain));
            if (masterBiasNames.count(exactKey)) {
                return masterBiasNames[exactKey];
            }
            std::string prefix = std::to_string(target.binningX) + "_" + std::to_string(target.binningY) + "_" +
                                 std::to_string(target.width) + "_" + std::to_string(target.height) + "_g";
            for (const auto& pair : masterBiasNames) {
                if (pair.first.find(prefix) == 0) {
                    return pair.second;
                }
            }
            return "";
        };

        auto findMatchingDark = [&](const PreprocessingGroup& target) -> const MasterDarkEntry* {
            auto searchWithGain = [&](bool requireGainMatch) -> const MasterDarkEntry* {
                const MasterDarkEntry* bestWithinTol = nullptr;
                double bestTolDiff = std::numeric_limits<double>::max();
                const MasterDarkEntry* bestLongestUnder = nullptr;
                double bestLongestExp = -1.0;

                for (const auto& d : masterDarks) {
                    if (d.binningX != target.binningX || d.binningY != target.binningY ||
                        d.width != target.width || d.height != target.height) {
                        continue;
                    }
                    if (requireGainMatch && (!d.hasGain || !target.hasGain || static_cast<int>(d.gain) != static_cast<int>(target.gain))) {
                        continue;
                    }

                    double diff = std::abs(d.exposure - target.exposure);
                    if (diff <= expTolerance) {
                        if (!bestWithinTol || diff < bestTolDiff - 1e-9 ||
                            (std::abs(diff - bestTolDiff) <= 1e-9 && d.exposure > bestWithinTol->exposure)) {
                            bestWithinTol = &d;
                            bestTolDiff = diff;
                        }
                    } else if (!strictDark && d.exposure <= target.exposure + expTolerance) {
                        if (d.exposure > bestLongestExp) {
                            bestLongestExp = d.exposure;
                            bestLongestUnder = &d;
                        }
                    }
                }
                return bestWithinTol ? bestWithinTol : bestLongestUnder;
            };

            const MasterDarkEntry* exact = searchWithGain(true);
            return exact ? exact : searchWithGain(false);
        };

        // 1. Stack (or Load Pre-Built) Biases
        for (const auto& g : groups) {
            if (g.type == "Bias") {
                std::string key = std::to_string(g.binningX) + "_" + std::to_string(g.binningY) + "_" + std::to_string(g.width) + "_" + std::to_string(g.height) + "_g" + std::to_string(static_cast<int>(g.gain));
                std::string shortKey = getShortNameKey(g, false, false);
                std::string masterName = outPrefix + "master_bias" + (shortKey.empty() ? "" : "_" + shortKey);
                std::string masterPath = outDir + "/" + masterName + ".fits";

                if (g.isMaster && g.filepaths.size() == 1) {
                    Logger::info("Preprocessing", QString("Using pre-built Master Bias directly: %1").arg(QString::fromStdString(g.filepaths[0])));
                    auto masterImg = ImageReader::readImageAuto(g.filepaths[0]);
                    workspace.registerElement(masterName, std::visit([](auto&& arg) -> WorkspaceElement { return arg; }, masterImg), openCalibStacks);
                    masterBiasNames[key] = masterName;
                    masterFilePaths[masterName] = g.filepaths[0];
                    if (m_stepCallback) {
                        m_stepCallback(currentStepIndex, 100, 0.0, true, true, true);
                    }
                    if (progress) {
                        progress((currentStepIndex + 1) * 100 / totalSteps);
                    }
                    currentStepIndex++;
                } else if (!overwriteMasters && QFileInfo::exists(QString::fromStdString(masterPath))) {
                    Logger::info("Preprocessing", QString("Found cached master bias at %1. Loading it.").arg(QString::fromStdString(masterPath)));
                    Logger::info("Preprocessing", QString("Step '%1' skipped: using cached master.").arg(QString::fromStdString(steps[currentStepIndex])));
                    auto masterImg = fits.readImage(masterPath);
                    workspace.registerElement(masterName, std::visit([](auto&& arg) -> WorkspaceElement { return arg; }, masterImg), openCalibStacks);
                    masterBiasNames[key] = masterName;
                    masterFilePaths[masterName] = masterPath;
                    if (m_stepCallback) {
                        m_stepCallback(currentStepIndex, 100, 0.0, true, true, true);
                    }
                    if (progress) {
                        progress((currentStepIndex + 1) * 100 / totalSteps);
                    }
                    currentStepIndex++;
                } else {
                    Logger::info("Preprocessing", QString("Stacking Master Bias for %1x%2 bin %3 gain %4").arg(g.width).arg(g.height).arg(g.binningX).arg(g.gain));

                    auto batch = ImageReader::readBatchAuto(g.filepaths);
                    std::string tempBatchName = "temp_bias_batch_" + key;
                    workspace.registerElement(tempBatchName, batch, false);

                    StackingAlgorithm stacker;
                    runStep(stacker, {
                        {"input_name", tempBatchName},
                        {"output_name", masterName},
                        {"visible", openCalibStacks ? "true" : "false"},
                        {"method", config.count("bias_dark_stack_method") ? config.at("bias_dark_stack_method") : "average"},
                        {"rejection", config.count("bias_dark_rejection") ? config.at("bias_dark_rejection") : "sigmaclip"},
                        {"sigma_low", config.count("bias_dark_sigma_low") ? config.at("bias_dark_sigma_low") : "3.0"},
                        {"sigma_high", config.count("bias_dark_sigma_high") ? config.at("bias_dark_sigma_high") : "3.0"},
                        {"scale_additive", config.count("bias_dark_scale_additive") ? config.at("bias_dark_scale_additive") : "false"},
                        {"scale_multiplicative", config.count("bias_dark_scale_multiplicative") ? config.at("bias_dark_scale_multiplicative") : "false"},
                        {"quantile_low", "0.2"},
                        {"quantile_high", "0.2"}
                    }, [&]() {
                        workspace.unregisterElement(tempBatchName);
                        masterBiasNames[key] = masterName;
                        auto masterElem = workspace.getElement(masterName);
                        fits.writeImage(masterPath, std::holds_alternative<GrayscaleImagePtr>(masterElem) ? ImageVariant{std::get<GrayscaleImagePtr>(masterElem)} : ImageVariant{std::get<RGBImagePtr>(masterElem)});
                        masterFilePaths[masterName] = masterPath;
                    });
                }
            }
        }

        // 2. Stack (or Load Pre-Built) Darks
        for (const auto& g : groups) {
            if (g.type == "Dark") {
                std::string shortKey = getShortNameKey(g, false, true);
                std::string key = std::to_string(g.binningX) + "_" + std::to_string(g.binningY) + "_" +
                                  std::to_string(g.width) + "_" + std::to_string(g.height) +
                                  "_g" + std::to_string(static_cast<int>(g.gain)) + "_" +
                                  (shortKey.empty() ? std::to_string(g.exposure) : shortKey);
                std::string masterName = outPrefix + "master_dark" + (shortKey.empty() ? "" : "_" + shortKey);
                std::string masterPath = outDir + "/" + masterName + ".fits";

                if (g.isMaster && g.filepaths.size() == 1) {
                    Logger::info("Preprocessing", QString("Using pre-built Master Dark directly (%1s, %2) as '%3': %4")
                        .arg(g.exposure)
                        .arg(g.hasGain ? QString("gain %1").arg(g.gain) : "no gain metadata")
                        .arg(QString::fromStdString(masterName), QString::fromStdString(g.filepaths[0])));
                    auto masterImg = ImageReader::readImageAuto(g.filepaths[0]);
                    workspace.registerElement(masterName, std::visit([](auto&& arg) -> WorkspaceElement { return arg; }, masterImg), openCalibStacks);
                    masterDarks.push_back({g.binningX, g.binningY, g.width, g.height, g.gain, g.hasGain, g.exposure, masterName});
                    masterFilePaths[masterName] = g.filepaths[0];
                    if (m_stepCallback) {
                        m_stepCallback(currentStepIndex, 100, 0.0, true, true, true);
                    }
                    if (progress) {
                        progress((currentStepIndex + 1) * 100 / totalSteps);
                    }
                    currentStepIndex++;
                } else if (!overwriteMasters && QFileInfo::exists(QString::fromStdString(masterPath))) {
                    Logger::info("Preprocessing", QString("Found cached master dark at %1. Loading it.").arg(QString::fromStdString(masterPath)));
                    Logger::info("Preprocessing", QString("Step '%1' skipped: using cached master.").arg(QString::fromStdString(steps[currentStepIndex])));
                    auto masterImg = fits.readImage(masterPath);
                    workspace.registerElement(masterName, std::visit([](auto&& arg) -> WorkspaceElement { return arg; }, masterImg), openCalibStacks);
                    masterDarks.push_back({g.binningX, g.binningY, g.width, g.height, g.gain, g.hasGain, g.exposure, masterName});
                    masterFilePaths[masterName] = masterPath;
                    if (m_stepCallback) {
                        m_stepCallback(currentStepIndex, 100, 0.0, true, true, true);
                    }
                    if (progress) {
                        progress((currentStepIndex + 1) * 100 / totalSteps);
                    }
                    currentStepIndex++;
                } else {
                    Logger::info("Preprocessing", QString("Stacking Master Dark for %1s exposure gain %2").arg(g.exposure).arg(g.gain));

                    auto batch = ImageReader::readBatchAuto(g.filepaths);
                    std::string tempBatchName = "temp_dark_batch_" + key;
                    workspace.registerElement(tempBatchName, batch, false);

                    StackingAlgorithm stacker;
                    runStep(stacker, {
                        {"input_name", tempBatchName},
                        {"output_name", masterName},
                        {"visible", openCalibStacks ? "true" : "false"},
                        {"method", config.count("bias_dark_stack_method") ? config.at("bias_dark_stack_method") : "average"},
                        {"rejection", config.count("bias_dark_rejection") ? config.at("bias_dark_rejection") : "sigmaclip"},
                        {"sigma_low", config.count("bias_dark_sigma_low") ? config.at("bias_dark_sigma_low") : "3.0"},
                        {"sigma_high", config.count("bias_dark_sigma_high") ? config.at("bias_dark_sigma_high") : "3.0"},
                        {"scale_additive", config.count("bias_dark_scale_additive") ? config.at("bias_dark_scale_additive") : "false"},
                        {"scale_multiplicative", config.count("bias_dark_scale_multiplicative") ? config.at("bias_dark_scale_multiplicative") : "false"},
                        {"quantile_low", "0.2"},
                        {"quantile_high", "0.2"}
                    }, [&]() {
                        workspace.unregisterElement(tempBatchName);
                        masterDarks.push_back({g.binningX, g.binningY, g.width, g.height, g.gain, g.hasGain, g.exposure, masterName});
                        auto masterElem = workspace.getElement(masterName);
                        fits.writeImage(masterPath, std::holds_alternative<GrayscaleImagePtr>(masterElem) ? ImageVariant{std::get<GrayscaleImagePtr>(masterElem)} : ImageVariant{std::get<RGBImagePtr>(masterElem)});
                        masterFilePaths[masterName] = masterPath;
                    });
                }
            }
        }

        // 3. Stack (or Load Pre-Built) Flats
        for (const auto& g : groups) {
            if (g.type == "Flat") {
                std::string key = std::to_string(g.binningX) + "_" + std::to_string(g.binningY) + "_" + std::to_string(g.width) + "_" + std::to_string(g.height) + "_g" + std::to_string(static_cast<int>(g.gain)) + "_" + g.filter;
                std::string shortKey = getShortNameKey(g, true, false);
                std::string masterName = outPrefix + "master_flat" + (shortKey.empty() ? "" : "_" + shortKey);
                std::string masterPath = outDir + "/" + masterName + ".fits";

                if (g.isMaster && g.filepaths.size() == 1) {
                    Logger::info("Preprocessing", QString("Using pre-built Master Flat directly: %1").arg(QString::fromStdString(g.filepaths[0])));
                    auto masterImg = ImageReader::readImageAuto(g.filepaths[0]);
                    workspace.registerElement(masterName, std::visit([](auto&& arg) -> WorkspaceElement { return arg; }, masterImg), openCalibStacks);
                    masterFlatNames[key] = masterName;
                    masterFilePaths[masterName] = g.filepaths[0];
                    if (m_stepCallback) {
                        m_stepCallback(currentStepIndex, 100, 0.0, true, true, true);
                    }
                    if (progress) {
                        progress((currentStepIndex + 1) * 100 / totalSteps);
                    }
                    currentStepIndex++;
                } else if (!overwriteMasters && QFileInfo::exists(QString::fromStdString(masterPath))) {
                    Logger::info("Preprocessing", QString("Found cached master flat at %1. Loading it.").arg(QString::fromStdString(masterPath)));
                    auto masterImg = fits.readImage(masterPath);
                    workspace.registerElement(masterName, std::visit([](auto&& arg) -> WorkspaceElement { return arg; }, masterImg), openCalibStacks);
                    masterFlatNames[key] = masterName;
                    masterFilePaths[masterName] = masterPath;
                    for (int step = 0; step < 2; ++step) {
                        Logger::info("Preprocessing", QString("Step '%1' skipped: using cached master.").arg(QString::fromStdString(steps[currentStepIndex])));
                        if (m_stepCallback) {
                            m_stepCallback(currentStepIndex, 100, 0.0, true, true, true);
                        }
                        if (progress) {
                            progress((currentStepIndex + 1) * 100 / totalSteps);
                        }
                        currentStepIndex++;
                    }
                } else {
                    // Resolve matching calibration master for flats
                    std::string biasMaster = findMatchingBias(g);
                    const MasterDarkEntry* matchedDark = findMatchingDark(g);

                    std::string finalDark = "";
                    std::string finalBias = "";
                    if (matchedDark) {
                        finalDark = matchedDark->masterName;
                    } else if (!biasMaster.empty()) {
                        finalBias = biasMaster;
                    }

                    Logger::info("Preprocessing", QString("Calibrating and Stacking Master Flat for filter %1 (%2s, gain %3) -> Dark: %4, Bias: %5")
                        .arg(QString::fromStdString(g.filter))
                        .arg(g.exposure)
                        .arg(g.gain)
                        .arg(matchedDark ? QString("%1 (%2s)").arg(QString::fromStdString(matchedDark->masterName)).arg(matchedDark->exposure) : "None")
                        .arg(finalBias.empty() ? "None" : QString::fromStdString(finalBias)));

                    auto batch = ImageReader::readBatchAuto(g.filepaths);
                    std::string tempBatchName = "temp_flat_batch_" + key;
                    workspace.registerElement(tempBatchName, batch, false);

                    std::string calibBatchName = "calib_flat_batch_" + key;

                    if (m_cancelCallback && m_cancelCallback()) {
                        throw std::runtime_error("Preprocessing cancelled by user.");
                    }

                    // 1. Calibrate Flats
                    CalibrationAlgorithm calibrator;
                    runStep(calibrator, {
                        {"input_name", tempBatchName},
                        {"output_name", calibBatchName},
                        {"visible", "false"},
                        {"bias_name", finalBias},
                        {"dark_name", finalDark},
                        {"flat_name", ""}, // No flat for flats
                        {"cosmetic_correction", "false"}
                    }, [&]() {
                        if (keepIntermediate) {
                            relocateBatchFiles(workspace, calibBatchName, "flat_calib", outDir, true);
                        }
                    });

                    // 2. Stack Flats
                    StackingAlgorithm stacker;
                    runStep(stacker, {
                        {"input_name", calibBatchName},
                        {"output_name", masterName},
                        {"visible", openCalibStacks ? "true" : "false"},
                        {"method", config.count("flat_stack_method") ? config.at("flat_stack_method") : "average"},
                        {"rejection", config.count("flat_rejection") ? config.at("flat_rejection") : "sigmaclip"},
                        {"sigma_low", config.count("flat_sigma_low") ? config.at("flat_sigma_low") : "3.0"},
                        {"sigma_high", config.count("flat_sigma_high") ? config.at("flat_sigma_high") : "3.0"},
                        {"scale_additive", config.count("flat_scale_additive") ? config.at("flat_scale_additive") : "false"},
                        {"scale_multiplicative", config.count("flat_scale_multiplicative") ? config.at("flat_scale_multiplicative") : "false"},
                        {"quantile_low", "0.2"},
                        {"quantile_high", "0.2"}
                    }, [&]() {
                        workspace.unregisterElement(tempBatchName);
                        if (!keepIntermediate) {
                            workspace.unregisterElement(calibBatchName);
                        }

                        auto masterElem = workspace.getElement(masterName);
                        masterFlatNames[key] = masterName;
                        fits.writeImage(masterPath, std::holds_alternative<GrayscaleImagePtr>(masterElem) ? ImageVariant{std::get<GrayscaleImagePtr>(masterElem)} : ImageVariant{std::get<RGBImagePtr>(masterElem)});
                    });
                }
            }
        }

        // 4. Calibrate & Register Lights
        for (const auto& g : groups) {
            if (g.type == "Light") {
                std::string key = std::to_string(g.binningX) + "_" + std::to_string(g.binningY) + "_" + std::to_string(g.width) + "_" + std::to_string(g.height) + "_g" + std::to_string(static_cast<int>(g.gain)) + "_" + g.filter + "_" + std::to_string(static_cast<int>(g.exposure));
                std::string calibBatchName = "calib_light_batch_" + key;

                std::string matchBiasKey = std::to_string(g.binningX) + "_" + std::to_string(g.binningY) + "_" + std::to_string(g.width) + "_" + std::to_string(g.height) + "_g" + std::to_string(static_cast<int>(g.gain));
                std::string biasMaster = findMatchingBias(g);
                const MasterDarkEntry* matchedDark = findMatchingDark(g);

                std::string finalDark = "";
                std::string finalBias = "";
                if (matchedDark) {
                    finalDark = matchedDark->masterName;
                } else if (!biasMaster.empty()) {
                    finalBias = biasMaster;
                }

                // Find matching master flat
                std::string flatMaster = "";
                std::string matchFlatKey = matchBiasKey + "_" + g.filter;
                if (masterFlatNames.count(matchFlatKey)) {
                    flatMaster = masterFlatNames[matchFlatKey];
                } else {
                    std::string keyPrefix = std::to_string(g.binningX) + "_" + std::to_string(g.binningY) + "_" + std::to_string(g.width) + "_" + std::to_string(g.height) + "_g";
                    std::string keySuffix = "_" + g.filter;
                    for (const auto& pair : masterFlatNames) {
                        if (pair.first.find(keyPrefix) == 0 && 
                            pair.first.length() >= keySuffix.length() &&
                            pair.first.compare(pair.first.length() - keySuffix.length(), keySuffix.length(), keySuffix) == 0) {
                            flatMaster = pair.second;
                            break;
                        }
                    }
                }

                Logger::info("Preprocessing", QString("Calibrating Light batch for filter %1 (%2s, gain %3) -> Dark: %4, Bias: %5, Flat: %6")
                    .arg(QString::fromStdString(g.filter))
                    .arg(g.exposure)
                    .arg(g.gain)
                    .arg(matchedDark ? QString("%1 (%2s)").arg(QString::fromStdString(matchedDark->masterName)).arg(matchedDark->exposure) : "None")
                    .arg(finalBias.empty() ? "None" : QString::fromStdString(finalBias))
                    .arg(flatMaster.empty() ? "None" : QString::fromStdString(flatMaster)));

                // Compute Light Calibration cache fingerprint
                std::vector<std::string> calibInputSigs;
                calibInputSigs.reserve(g.filepaths.size() + 3);
                for (const auto& fp : g.filepaths) {
                    calibInputSigs.push_back(StageCache::fileSignature(fp));
                }
                calibInputSigs.push_back("bias=" + (finalBias.empty() ? std::string("none") : (masterFilePaths.count(finalBias) ? StageCache::fileSignature(masterFilePaths[finalBias]) : finalBias)));
                calibInputSigs.push_back("dark=" + (finalDark.empty() ? std::string("none") : (masterFilePaths.count(finalDark) ? StageCache::fileSignature(masterFilePaths[finalDark]) : finalDark)));
                calibInputSigs.push_back("flat=" + (flatMaster.empty() ? std::string("none") : (masterFilePaths.count(flatMaster) ? StageCache::fileSignature(masterFilePaths[flatMaster]) : flatMaster)));

                std::string cosmeticCfaMode = (debayer || cfaDrizzle) ? "true" : "auto";
                std::string calibStageDir = StageCache::stageDir(outDir, "calib_" + key);
                // Note: bias/dark/flat file signatures are already hashed in calibInputSigs;
                // avoid hashing prefixed workspace names so different out_prefix runs share Stage 1 cache.
                std::string calibFp = StageCache::computeFingerprint("calibrate_light", calibInputSigs, {
                    {"has_bias", finalBias.empty() ? "0" : "1"},
                    {"has_dark", finalDark.empty() ? "0" : "1"},
                    {"has_flat", flatMaster.empty() ? "0" : "1"},
                    {"cosmetic_correction", cosmeticCorrection ? "1" : "0"},
                    {"hot_sigma", cosmeticHotSigma},
                    {"cold_sigma", cosmeticColdSigma},
                    {"cosmetic_cfa", cosmeticCfaMode}
                });

                std::vector<CachedFrameEntry> cachedEntries;
                if (useCache && StageCache::loadBatchManifest(calibStageDir, calibFp, cachedEntries, true)) {
                    Logger::info("Preprocessing", QString("Cache hit for Light Calibration (%1 frames) in %2")
                                 .arg(cachedEntries.size()).arg(QString::fromStdString(calibStageDir)));
                    workspace.registerElement(calibBatchName, buildBatchFromCache(cachedEntries), false);
                    markStepCached();
                } else {
                    auto batch = ImageReader::readBatchAuto(g.filepaths);
                    std::string tempBatchName = "temp_light_batch_" + key;
                    workspace.registerElement(tempBatchName, batch, false);

                    std::map<std::string, std::string> calibCfg = {
                        {"input_name", tempBatchName},
                        {"output_name", calibBatchName},
                        {"visible", "false"},
                        {"bias_name", finalBias},
                        {"dark_name", finalDark},
                        {"flat_name", flatMaster},
                        {"cosmetic_correction", cosmeticCorrection ? "true" : "false"},
                        {"hot_sigma", cosmeticHotSigma},
                        {"cold_sigma", cosmeticColdSigma},
                        {"cosmetic_cfa", cosmeticCfaMode}
                    };
                    if (useCache) {
                        StageCache::resetStageDir(calibStageDir);
                        calibCfg["output_dir"] = calibStageDir;
                    }

                    CalibrationAlgorithm calibrator;
                    runStep(calibrator, calibCfg, [&]() {
                        workspace.unregisterElement(tempBatchName);
                        if (useCache && workspace.contains(calibBatchName)) {
                            StageCache::saveBatchManifest(calibStageDir, "calibrate_light", calibFp,
                                std::get<ImageBatchPtr>(workspace.getElement(calibBatchName)), false);
                        }
                        if (keepIntermediate) {
                            relocateBatchFiles(workspace, calibBatchName, "light_calib", outDir, !useCache);
                        }
                    });
                }

                std::string registerInputName = calibBatchName;
                std::string upstreamFp = calibFp;

                // Optionally Debayer (skipped when CFA Sparse Drizzle is enabled so raw Bayer photosites are drizzled directly)
                if (debayer && !cfaDrizzle) {
                    std::string debayerBatchName = "debayer_light_batch_" + key;
                    std::string greenEq = config.count("green_equalize") ? config.at("green_equalize") : "false";
                    std::string debayerStageDir = StageCache::stageDir(outDir, "debayer_" + key);
                    std::string debayerFp = StageCache::computeFingerprint("debayer_light", {calibFp}, {
                        {"pattern", bayerPattern},
                        {"method", debayerMethod},
                        {"green_equalize", greenEq}
                    });

                    if (useCache && StageCache::loadBatchManifest(debayerStageDir, debayerFp, cachedEntries, true)) {
                        Logger::info("Preprocessing", QString("Cache hit for Debayer (%1 frames) in %2")
                                     .arg(cachedEntries.size()).arg(QString::fromStdString(debayerStageDir)));
                        workspace.registerElement(debayerBatchName, buildBatchFromCache(cachedEntries), false);
                        if (!keepIntermediate) {
                            workspace.unregisterElement(calibBatchName);
                        }
                        markStepCached();
                    } else {
                        Logger::info("Preprocessing", "Debayering calibrated lights...");
                        std::map<std::string, std::string> debayerCfg = {
                            {"input_name", calibBatchName},
                            {"output_name", debayerBatchName},
                            {"visible", "false"},
                            {"pattern", bayerPattern},
                            {"method", debayerMethod},
                            {"green_equalize", greenEq}
                        };
                        if (useCache) {
                            StageCache::resetStageDir(debayerStageDir);
                            debayerCfg["output_dir"] = debayerStageDir;
                        }
                        DebayerAlgorithm debayerer;
                        runStep(debayerer, debayerCfg, [&]() {
                            if (useCache && workspace.contains(debayerBatchName)) {
                                StageCache::saveBatchManifest(debayerStageDir, "debayer_light", debayerFp,
                                    std::get<ImageBatchPtr>(workspace.getElement(debayerBatchName)), false);
                            }
                            if (keepIntermediate) {
                                relocateBatchFiles(workspace, debayerBatchName, "light_calib", outDir, !useCache);
                            } else {
                                workspace.unregisterElement(calibBatchName);
                            }
                        });
                    }
                    registerInputName = debayerBatchName;
                    upstreamFp = debayerFp;
                } else if (cfaDrizzle) {
                    Logger::info("Preprocessing", QString("CFA Sparse Drizzle enabled (%1): skipping pre-registration debayering and retaining raw calibrated CFA frames.")
                                 .arg(QString::fromStdString(bayerPattern)));
                }

                std::string starMinSnr = config.count("star_min_snr") ? config.at("star_min_snr") : "4.0";
                std::string starMinFwhm = config.count("star_min_fwhm") ? config.at("star_min_fwhm") : "1.5";
                std::string starDetectMethod = config.count("star_detection_method") ? config.at("star_detection_method") : "adaptive";
                std::string starMaxStars = config.count("star_max_stars") ? config.at("star_max_stars") : "10000";
                std::string starMaxRefinedStars = config.count("star_max_refined_stars") ? config.at("star_max_refined_stars") : "250";
                std::string starMaxEcc = config.count("star_max_eccentricity") ? config.at("star_max_eccentricity") : "0.9";
                std::string transModel = config.count("transformation_model") ? config.at("transformation_model") : "rigid";
                std::string registerMaxStars = config.count("register_max_stars") ? config.at("register_max_stars") : starMaxRefinedStars;

                // Star finding (metadata-only cache)
                std::string starsStageDir = StageCache::stageDir(outDir, "stars_" + key);
                std::map<std::string, std::string> starsFpParams = {
                    {"detection_method", starDetectMethod},
                    {"snr_min", starMinSnr},
                    {"min_fwhm", starMinFwhm},
                    {"max_stars", starMaxStars},
                    {"max_refined_stars", starMaxRefinedStars},
                    {"max_eccentricity", starMaxEcc}
                };
                if (cfaDrizzle) {
                    starsFpParams["bayer_pattern"] = bayerPattern;
                }
                std::string starsFp = StageCache::computeFingerprint("star_finding", {upstreamFp}, starsFpParams);

                auto buildStarCfg = [&]() {
                    std::map<std::string, std::string> cfg = {
                        {"input_name", registerInputName},
                        {"detection_method", starDetectMethod},
                        {"snr_min", starMinSnr},
                        {"min_fwhm", starMinFwhm},
                        {"max_stars", starMaxStars},
                        {"max_refined_stars", starMaxRefinedStars},
                        {"max_eccentricity", starMaxEcc}
                    };
                    if (cfaDrizzle) {
                        cfg["bayer_pattern"] = bayerPattern;
                    }
                    return cfg;
                };

                if (useCache && StageCache::loadBatchManifest(starsStageDir, starsFp, cachedEntries, false)) {
                    auto targetBatch = std::get<ImageBatchPtr>(workspace.getElement(registerInputName));
                    if (targetBatch && static_cast<int>(cachedEntries.size()) == targetBatch->count()) {
                        for (size_t i = 0; i < cachedEntries.size(); ++i) {
                            targetBatch->setFrameMetadata(static_cast<int>(i), cachedEntries[i].metadata);
                        }
                        Logger::info("Preprocessing", QString("Cache hit for Star Finding (%1 frames) in %2")
                                     .arg(cachedEntries.size()).arg(QString::fromStdString(starsStageDir)));
                        markStepCached();
                    } else {
                        Logger::info("Preprocessing", "Detecting stars in calibrated light frames...");
                        StarFindingAlgorithm finder;
                        runStep(finder, buildStarCfg(), [&]() {
                            if (useCache && workspace.contains(registerInputName)) {
                                StageCache::saveBatchManifest(starsStageDir, "star_finding", starsFp,
                                    std::get<ImageBatchPtr>(workspace.getElement(registerInputName)), true);
                            }
                        });
                    }
                } else {
                    Logger::info("Preprocessing", "Detecting stars in calibrated light frames...");
                    StarFindingAlgorithm finder;
                    runStep(finder, buildStarCfg(), [&]() {
                        if (useCache && workspace.contains(registerInputName)) {
                            StageCache::saveBatchManifest(starsStageDir, "star_finding", starsFp,
                                std::get<ImageBatchPtr>(workspace.getElement(registerInputName)), true);
                        }
                    });
                }

                // Register batch (metadata-only cache)
                std::string refIdxStr = config.count("ref_frame_index") ? config.at("ref_frame_index") : "";
                std::string refStratStr = config.count("reference_strategy") ? config.at("reference_strategy") : "snr";
                std::string matchTolStr = config.count("match_tolerance") ? config.at("match_tolerance") : "1.5";
                std::string regStageDir = StageCache::stageDir(outDir, "register_" + key);
                std::string regFp = StageCache::computeFingerprint("register", {starsFp}, {
                    {"ref_frame_index", refIdxStr},
                    {"reference_strategy", refStratStr},
                    {"max_stars", registerMaxStars},
                    {"match_tolerance", matchTolStr},
                    {"transformation_model", transModel}
                });

                if (useCache && StageCache::loadBatchManifest(regStageDir, regFp, cachedEntries, false)) {
                    auto targetBatch = std::get<ImageBatchPtr>(workspace.getElement(registerInputName));
                    if (targetBatch && static_cast<int>(cachedEntries.size()) == targetBatch->count()) {
                        for (size_t i = 0; i < cachedEntries.size(); ++i) {
                            targetBatch->setFrameSelected(static_cast<int>(i), cachedEntries[i].selected);
                            targetBatch->setFrameMetadata(static_cast<int>(i), cachedEntries[i].metadata);
                        }
                        Logger::info("Preprocessing", QString("Cache hit for Registration (%1 frames) in %2")
                                     .arg(cachedEntries.size()).arg(QString::fromStdString(regStageDir)));
                        markStepCached();
                    } else {
                        Logger::info("Preprocessing", "Registering calibrated light frames...");
                        RegisterAlgorithm registerer;
                        runStep(registerer, {
                            {"input_name", registerInputName},
                            {"ref_frame_index", refIdxStr},
                            {"reference_strategy", refStratStr},
                            {"max_stars", registerMaxStars},
                            {"match_tolerance", matchTolStr},
                            {"transformation_model", transModel}
                        }, [&]() {
                            if (useCache && workspace.contains(registerInputName)) {
                                StageCache::saveBatchManifest(regStageDir, "register", regFp,
                                    std::get<ImageBatchPtr>(workspace.getElement(registerInputName)), true);
                            }
                        });
                    }
                } else {
                    Logger::info("Preprocessing", "Registering calibrated light frames...");
                    RegisterAlgorithm registerer;
                    runStep(registerer, {
                        {"input_name", registerInputName},
                        {"ref_frame_index", refIdxStr},
                        {"reference_strategy", refStratStr},
                        {"max_stars", registerMaxStars},
                        {"match_tolerance", matchTolStr},
                        {"transformation_model", transModel}
                    }, [&]() {
                        if (useCache && workspace.contains(registerInputName)) {
                            StageCache::saveBatchManifest(regStageDir, "register", regFp,
                                std::get<ImageBatchPtr>(workspace.getElement(registerInputName)), true);
                        }
                    });
                }


                std::string finalBatchName = outPrefix + "preprocessed_lights_" + g.filter;
                workspace.renameElement(registerInputName, finalBatchName);
                Logger::info("Preprocessing", QString("Registered Lights batch as '%1' in workspace.").arg(QString::fromStdString(finalBatchName)));
            }
        }

    } else if (stage == "align_stack") {
        Logger::header("Preprocessing", "Starting Alignment & Stacking Stage");

        std::string registeredBatchName = config.at("registered_light_batch_name");
        std::vector<std::string> batchNames = splitString(registeredBatchName, ';');

        bool alignMutually = config.count("align_mutually") ? (config.at("align_mutually") == "true") : true;

        struct BatchRegistration {
            std::string name;
            int bestFrameIdx;
            double maxSnr;
            std::vector<Star> refStars;
        };
        std::vector<BatchRegistration> batchRegs;

        bool runBGE = config.count("run_bge") ? (config.at("run_bge") == "true") : true;

        // 1. Finalize Registration
        if (m_stepCallback) {
            m_stepCallback(currentStepIndex, 0, 0.0, false, false, false);
        }
        stepTimer.start();

        std::vector<std::string> currentBatchNames = batchNames;

        // Pass 1: Find local reference frame and ensure stars exist for each batch
        for (const auto& name : batchNames) {
            if (m_cancelCallback && m_cancelCallback()) {
                throw std::runtime_error("Preprocessing cancelled by user.");
            }
            if (!workspace.contains(name)) {
                throw std::runtime_error("Workspace does not contain preprocessed batch: " + name);
            }

            auto batch = std::get<ImageBatchPtr>(workspace.getElement(name));
            int count = batch->count();

            int bestFrameIdx = -1;
            double maxSnr = -1.0;

            for (int i = 0; i < count; ++i) {
                if (batch->isFrameSelected(i)) {
                    auto meta = batch->frameMetadata(i);
                    if (meta.registered && meta.snr > maxSnr) {
                        maxSnr = meta.snr;
                        bestFrameIdx = i;
                    }
                }
            }

            if (bestFrameIdx == -1) {
                for (int i = 0; i < count; ++i) {
                    if (batch->isFrameSelected(i)) {
                        bestFrameIdx = i;
                        break;
                    }
                }
            }

            if (bestFrameIdx == -1) {
                throw std::runtime_error("No approved frames found in batch " + name + " for alignment.");
            }

            Logger::info("Preprocessing", QString("Selected local reference frame: index %1 (SNR = %2) for batch %3")
                         .arg(bestFrameIdx).arg(maxSnr).arg(QString::fromStdString(name)));

            FrameMetadata bestFrameMeta = batch->frameMetadata(bestFrameIdx);
            if (!bestFrameMeta.registered) {
                bestFrameMeta.registered = true;
                bestFrameMeta.transform = {1.0, 0.0, 0.0, 0.0, 1.0, 0.0};
                bestFrameMeta.dx = 0.0;
                bestFrameMeta.dy = 0.0;
                bestFrameMeta.theta = 0.0;
                batch->setFrameMetadata(bestFrameIdx, bestFrameMeta);
            }

            // Retrieve registered stars of the local reference frame.
            std::vector<Star> refStars = bestFrameMeta.stars;
            if (refStars.size() < 3) {
                Logger::info("Preprocessing", QString("Detecting stars on local reference frame (index %1) for mutual alignment...")
                             .arg(bestFrameIdx));
                ImageVariant refFrame = batch->getImage(bestFrameIdx);
                bool stage2Cfa = config.count("cfa_drizzle") && (config.at("cfa_drizzle") == "true");
                std::string stage2Bayer = config.count("bayer_pattern") ? config.at("bayer_pattern") : "RGGB";
                GrayscaleImagePtr refChannel = nullptr;
                if (stage2Cfa && std::holds_alternative<GrayscaleImagePtr>(refFrame)) {
                    refChannel = Warping::extractCFAGreenChannel(std::get<GrayscaleImagePtr>(refFrame), stage2Bayer);
                } else {
                    refChannel = getRegistrationChannel(refFrame);
                }
                if (!refChannel) {
                    throw std::runtime_error("Failed to extract registration channel from reference frame " + std::to_string(bestFrameIdx));
                }
                std::string starMinSnr = config.count("star_min_snr") ? config.at("star_min_snr") : "4.0";
                std::string starMinFwhm = config.count("star_min_fwhm") ? config.at("star_min_fwhm") : "1.5";
                std::string starDetectMethod = config.count("star_detection_method") ? config.at("star_detection_method") : "adaptive";
                std::string starMaxStars = config.count("star_max_stars") ? config.at("star_max_stars") : "10000";
                std::string starMaxRefinedStars = config.count("star_max_refined_stars") ? config.at("star_max_refined_stars") : "250";
                std::string starMaxEcc = config.count("star_max_eccentricity") ? config.at("star_max_eccentricity") : "0.9";

                double snrMin = std::stod(starMinSnr);
                double minFwhm = std::stod(starMinFwhm);
                int maxStars = std::stoi(starMaxStars);
                int maxRefined = std::stoi(starMaxRefinedStars);
                double maxEcc = std::stod(starMaxEcc);

                refStars = StarFinder::findStars(refChannel, maxStars, snrMin, starDetectMethod, 10, minFwhm, maxEcc, maxRefined);

                bestFrameMeta.stars = refStars;
                batch->setFrameMetadata(bestFrameIdx, bestFrameMeta);
            }

            batchRegs.push_back({name, bestFrameIdx, maxSnr, refStars});
        }

        // Pass 2: Find global reference batch (highest SNR reference frame overall)
        std::string globalRefBatchName = "";
        std::vector<Star> globalRefStars;
        double globalMaxSnr = -1.0;

        for (const auto& reg : batchRegs) {
            if (reg.maxSnr > globalMaxSnr) {
                globalMaxSnr = reg.maxSnr;
                globalRefBatchName = reg.name;
                globalRefStars = reg.refStars;
            }
        }

        if (globalRefBatchName.empty() && !batchRegs.empty()) {
            globalRefBatchName = batchRegs[0].name;
            globalRefStars = batchRegs[0].refStars;
        }

        Logger::info("Preprocessing", QString("Selected global reference batch: '%1' (SNR = %2)")
                     .arg(QString::fromStdString(globalRefBatchName)).arg(globalMaxSnr));

        // Pass 3: Compute and apply final transformations for each batch
        double matchTolerance = std::stod(config.count("match_tolerance") ? config.at("match_tolerance") : "1.5");
        bool useAffine = (config.count("transformation_model") && config.at("transformation_model") == "affine");
        int maxStars = std::stoi(config.count("star_max_refined_stars") ? config.at("star_max_refined_stars") : "250");

        for (const auto& reg : batchRegs) {
            if (m_cancelCallback && m_cancelCallback()) {
                throw std::runtime_error("Preprocessing cancelled by user.");
            }

            auto batch = std::get<ImageBatchPtr>(workspace.getElement(reg.name));
            int count = batch->count();

            // Find T_mutual that maps this batch's local ref to the global ref
            std::array<double, 6> T_mutual = {1.0, 0.0, 0.0, 0.0, 1.0, 0.0};
            if (alignMutually && reg.name != globalRefBatchName) {
                Logger::info("Preprocessing", QString("Matching reference frame of batch '%1' to global reference...")
                             .arg(QString::fromStdString(reg.name)));
                auto alignRes = ConstellationMatcher::match(globalRefStars, reg.refStars, 7, matchTolerance, useAffine, maxStars);
                if (!alignRes.success) {
                    throw std::runtime_error("Failed to mutually align reference frame of batch " + reg.name + 
                                             " to the global reference frame. Verify that the frames overlap and contain matching star patterns.");
                }
                T_mutual = alignRes.transform;
                Logger::success("Preprocessing", QString("Mutual alignment of batch '%1' successful: dx=%2, dy=%3, theta=%4")
                                .arg(QString::fromStdString(reg.name)).arg(alignRes.dx).arg(alignRes.dy).arg(alignRes.theta));
            }

            // We compose the transformation: T_final = T_mutual * T_local_inv * T_original
            FrameMetadata localRefMeta = batch->frameMetadata(reg.bestFrameIdx);
            std::array<double, 6> T_local_inv = MathUtils::invertAffine(localRefMeta.transform);
            std::array<double, 6> T_combined = MathUtils::multiplyAffine(T_mutual, T_local_inv);

            // Apply combined transform to all approved frames in the batch
            for (int i = 0; i < count; ++i) {
                if (batch->isFrameSelected(i)) {
                    FrameMetadata meta = batch->frameMetadata(i);
                    if (meta.registered) {
                        std::array<double, 6> T_final = MathUtils::multiplyAffine(T_combined, meta.transform);
                        meta.transform = T_final;
                        meta.dx = T_final[2];
                        meta.dy = T_final[5];
                        meta.theta = std::atan2(T_final[3] - T_final[1], T_final[0] + T_final[4]);
                        batch->setFrameMetadata(i, meta);
                    }
                }
            }
        }

        // Calculate global average center offsets if needed
        bool hasCustomRef = false;
        double globalRefDx = 0.0;
        double globalRefDy = 0.0;
        double globalRefTheta = 0.0;
        std::string alignRefMode = config.count("align_ref_mode") ? config.at("align_ref_mode") : "average_center";

        if (alignMutually && !globalRefBatchName.empty()) {
            if (alignRefMode == "average_center") {
                auto globalBatch = std::get<ImageBatchPtr>(workspace.getElement(globalRefBatchName));
                int globalCount = globalBatch->count();
                double sumDx = 0.0;
                double sumDy = 0.0;
                int validCount = 0;
                for (int i = 0; i < globalCount; ++i) {
                    if (globalBatch->isFrameSelected(i)) {
                        FrameMetadata meta = globalBatch->frameMetadata(i);
                        if (meta.registered) {
                            sumDx += meta.dx;
                            sumDy += meta.dy;
                            validCount++;
                        }
                    }
                }
                if (validCount > 0) {
                    double avgDx = sumDx / validCount;
                    double avgDy = sumDy / validCount;
                    double minDist = std::numeric_limits<double>::max();
                    int centerFrameIdx = -1;
                    for (int i = 0; i < globalCount; ++i) {
                        if (globalBatch->isFrameSelected(i)) {
                            FrameMetadata meta = globalBatch->frameMetadata(i);
                            if (meta.registered) {
                                double dist = (meta.dx - avgDx) * (meta.dx - avgDx) + 
                                              (meta.dy - avgDy) * (meta.dy - avgDy);
                                if (dist < minDist) {
                                    minDist = dist;
                                    centerFrameIdx = i;
                                }
                            }
                        }
                    }
                    if (centerFrameIdx != -1) {
                        FrameMetadata centerMeta = globalBatch->frameMetadata(centerFrameIdx);
                        globalRefDx = centerMeta.dx;
                        globalRefDy = centerMeta.dy;
                        globalRefTheta = centerMeta.theta;
                        hasCustomRef = true;
                        Logger::info("Preprocessing", QString("Global Average Center Mode: Selected frame %1 in batch '%2' as center reference (offsets relative to global ref: dx=%3, dy=%4, theta=%5)")
                                     .arg(centerFrameIdx)
                                     .arg(QString::fromStdString(globalRefBatchName))
                                     .arg(globalRefDx).arg(globalRefDy).arg(globalRefTheta));
                    }
                }
            } else if (alignRefMode == "registration") {
                globalRefDx = 0.0;
                globalRefDy = 0.0;
                globalRefTheta = 0.0;
                hasCustomRef = true;
            }
        }

        if (m_stepCallback) {
            m_stepCallback(currentStepIndex, 100, stepTimer.elapsed() / 1000.0, true, true, false);
        }
        if (progress) {
            progress((currentStepIndex + 1) * 100 / totalSteps);
        }
        currentStepIndex++;

        auto markStepCachedStage2 = [&]() {
            if (m_stepCallback) {
                m_stepCallback(currentStepIndex, 100, 0.0, true, true, true);
            }
            if (progress) {
                progress((currentStepIndex + 1) * 100 / totalSteps);
            }
            currentStepIndex++;
        };

        // 1.5 Background Normalization Phase (BGE)
        bool cfaDrizzle = config.count("cfa_drizzle") ? (config.at("cfa_drizzle") == "true") : false;
        std::string bayerPattern = config.count("bayer_pattern") ? config.at("bayer_pattern") : "RGGB";

        if (runBGE) {
            for (size_t k = 0; k < batchNames.size(); ++k) {
                std::string name = batchNames[k];
                std::string bgeBatchName = name + "_bge";
                int bestFrameIdx = batchRegs[k].bestFrameIdx;
                
                int cols = config.count("bge_grid_cols") ? std::stoi(config.at("bge_grid_cols")) : 10;
                int rows = config.count("bge_grid_rows") ? std::stoi(config.at("bge_grid_rows")) : 10;
                int gridSize = std::max(cols, rows);

                std::map<std::string, std::string> bgeConfig = {
                    {"input_name", name},
                    {"output_name", bgeBatchName},
                    {"visible", "false"},
                    {"order", config.count("bge_poly_order") ? config.at("bge_poly_order") : "3"},
                    {"grid_size", std::to_string(gridSize)},
                    {"method", config.count("bge_model_method") ? config.at("bge_model_method") : "Polynomial"},
                    {"correction_mode", config.count("bge_correction_mode") ? config.at("bge_correction_mode") : "Subtraction"},
                    {"rbf_smoothing", config.count("bge_rbf_smoothing") ? config.at("bge_rbf_smoothing") : "0.01"},
                    {"auto_exclude", config.count("bge_auto_exclude") ? config.at("bge_auto_exclude") : "false"},
                    {"max_deviation", config.count("bge_max_deviation") ? config.at("bge_max_deviation") : "3.0"},
                    {"max_structure", config.count("bge_max_structure") ? config.at("bge_max_structure") : "1.5"},
                    {"normalize", "true"},
                    {"ref_frame_index", std::to_string(bestFrameIdx)}
                };
                if (cfaDrizzle) {
                    bgeConfig["bayer_pattern"] = bayerPattern;
                }

                auto inBatch = std::get<ImageBatchPtr>(workspace.getElement(name));
                bool canCacheBge = useCache && !outDir.empty() && inBatch && inBatch->count() > 0 && !inBatch->frameFilepath(0).empty();
                // Strip outPrefix so different workflow variants (e.g. drizzle vs interpolate) share the BGE cache
                std::string stage2Prefix = (config.count("out_prefix") && !config.at("out_prefix").empty())
                    ? (config.at("out_prefix") + "_")
                    : "";
                std::string bgeBaseKey = name;
                if (!stage2Prefix.empty() && bgeBaseKey.rfind(stage2Prefix, 0) == 0) {
                    bgeBaseKey = bgeBaseKey.substr(stage2Prefix.size());
                }
                std::string bgeStageDir = StageCache::stageDir(outDir, "bge_" + bgeBaseKey + (cfaDrizzle ? "_cfa" : ""));
                std::map<std::string, std::string> bgeFpParams = {
                    {"order", bgeConfig["order"]},
                    {"grid_size", bgeConfig["grid_size"]},
                    {"method", bgeConfig["method"]},
                    {"rbf_smoothing", bgeConfig["rbf_smoothing"]},
                    {"auto_exclude", bgeConfig["auto_exclude"]},
                    {"max_deviation", bgeConfig["max_deviation"]},
                    {"max_structure", bgeConfig["max_structure"]},
                    {"normalize", bgeConfig["normalize"]},
                    {"ref_frame_index", bgeConfig["ref_frame_index"]}
                };
                if (cfaDrizzle) {
                    bgeFpParams["bayer_pattern"] = bayerPattern;
                }
                std::string bgeFp = canCacheBge ? StageCache::computeFingerprint("bge", batchInputSignatures(inBatch, true), bgeFpParams) : "";

                std::vector<CachedFrameEntry> cachedEntries;
                if (canCacheBge && StageCache::loadBatchManifest(bgeStageDir, bgeFp, cachedEntries, true)) {
                    Logger::info("Preprocessing", QString("Cache hit for Background Normalization (%1 frames) in %2")
                                 .arg(cachedEntries.size()).arg(QString::fromStdString(bgeStageDir)));
                    workspace.registerElement(bgeBatchName, buildBatchFromCache(cachedEntries), false);
                    currentBatchNames[k] = bgeBatchName;
                    batchRegs[k].name = bgeBatchName;
                    markStepCachedStage2();
                } else {
                    if (canCacheBge) {
                        StageCache::resetStageDir(bgeStageDir);
                        bgeConfig["output_dir"] = bgeStageDir;
                    }
                    BackgroundExtractionAlgorithm bge;
                    Logger::info("Preprocessing", QString("Running Background Normalization on batch '%1'...").arg(QString::fromStdString(name)));
                    runStep(bge, bgeConfig, [&]() {
                        if (canCacheBge && workspace.contains(bgeBatchName)) {
                            StageCache::saveBatchManifest(bgeStageDir, "bge", bgeFp,
                                std::get<ImageBatchPtr>(workspace.getElement(bgeBatchName)), false);
                        }
                        currentBatchNames[k] = bgeBatchName;
                        batchRegs[k].name = bgeBatchName;
                    });
                }
            }
        }

        std::vector<std::string> finalMasterNames;
        std::vector<std::vector<ImageOperations::FrameTransformInfo>> allBatchFrameTransforms;

        // 3. Align and Stack Phase: Align and stack each batch
        for (size_t k = 0; k < currentBatchNames.size(); ++k) {
            std::string name = currentBatchNames[k];
            std::string origName = batchNames[k];

            if (m_cancelCallback && m_cancelCallback()) {
                throw std::runtime_error("Preprocessing cancelled by user.");
            }

            std::string alignedBatchName = name + "_aligned";
            std::string interpMethod = config.count("interpolation_method") ? config.at("interpolation_method") : "drizzle";
            bool useCfaDrizzle = cfaDrizzle && (interpMethod == "drizzle" || interpMethod == "cfa_drizzle");
            std::map<std::string, std::string> alignConfig = {
                {"input_name", name},
                {"output_name", alignedBatchName},
                {"visible", "false"},
                {"drizzle_scale", std::to_string(drizzleScale)},
                {"reference_mode", alignRefMode},
                {"interpolation_method", interpMethod},
                {"drop_shrink", std::to_string(dropShrink)},
                {"evict_cache", "true"}
            };
            if (useCfaDrizzle) {
                alignConfig["cfa_drizzle"] = "true";
                alignConfig["bayer_pattern"] = bayerPattern;
            }
            if (hasCustomRef) {
                alignConfig["ref_dx"] = QString::number(globalRefDx, 'g', 17).toStdString();
                alignConfig["ref_dy"] = QString::number(globalRefDy, 'g', 17).toStdString();
                alignConfig["ref_theta"] = QString::number(globalRefTheta, 'g', 17).toStdString();
            }

            auto alignInBatch = std::get<ImageBatchPtr>(workspace.getElement(name));
            bool canCacheAlign = useCache && !outDir.empty() && alignInBatch && alignInBatch->count() > 0 && !alignInBatch->frameFilepath(0).empty();
            std::string stage2Prefix = (config.count("out_prefix") && !config.at("out_prefix").empty())
                ? (config.at("out_prefix") + "_")
                : "";
            std::string alignBaseKey = origName;
            if (!stage2Prefix.empty() && alignBaseKey.rfind(stage2Prefix, 0) == 0) {
                alignBaseKey = alignBaseKey.substr(stage2Prefix.size());
            }
            std::string alignMethodKey = useCfaDrizzle ? "cfa_drizzle" : interpMethod;
            std::string alignStageDir = StageCache::stageDir(outDir, "align_" + alignBaseKey + "_" + alignMethodKey);
            std::map<std::string, std::string> alignFpParams = {
                {"drizzle_scale", alignConfig["drizzle_scale"]},
                {"reference_mode", alignConfig["reference_mode"]},
                {"interpolation_method", alignConfig["interpolation_method"]},
                {"drop_shrink", alignConfig["drop_shrink"]}
            };
            if (useCfaDrizzle) {
                alignFpParams["cfa_drizzle"] = "true";
                alignFpParams["bayer_pattern"] = bayerPattern;
            }
            if (hasCustomRef) {
                alignFpParams["ref_dx"] = alignConfig["ref_dx"];
                alignFpParams["ref_dy"] = alignConfig["ref_dy"];
                alignFpParams["ref_theta"] = alignConfig["ref_theta"];
            }
            std::string alignFp = canCacheAlign
                ? StageCache::computeFingerprint("align", batchInputSignatures(alignInBatch, true), alignFpParams)
                : "";

            std::vector<CachedFrameEntry> cachedAlignEntries;
            if (canCacheAlign && StageCache::loadBatchManifest(alignStageDir, alignFp, cachedAlignEntries, true)) {
                Logger::info("Preprocessing", QString("Cache hit for Alignment (%1 frames) in %2")
                             .arg(cachedAlignEntries.size()).arg(QString::fromStdString(alignStageDir)));
                workspace.registerElement(alignedBatchName, buildBatchFromCache(cachedAlignEntries), false);
                markStepCachedStage2();
            } else {
                Logger::info("Preprocessing", QString("Aligning light frames to reference for batch %1...").arg(QString::fromStdString(name)));
                if (canCacheAlign) {
                    StageCache::resetStageDir(alignStageDir);
                    alignConfig["output_dir"] = alignStageDir;
                }
                AlignAlgorithm aligner;
                runStep(aligner, alignConfig, [&]() {
                    if (canCacheAlign && workspace.contains(alignedBatchName)) {
                        StageCache::saveBatchManifest(alignStageDir, "align", alignFp,
                            std::get<ImageBatchPtr>(workspace.getElement(alignedBatchName)), false);
                    }
                    if (keepIntermediate) {
                        relocateBatchFiles(workspace, alignedBatchName, "light_align", outDir, !canCacheAlign);
                    }
                });
            }

            std::vector<ImageOperations::FrameTransformInfo> batchFrames;
            std::string sourceBatchName = workspace.contains(alignedBatchName) ? alignedBatchName : (workspace.contains(name) ? name : "");
            if (!sourceBatchName.empty()) {
                auto batch = std::get<ImageBatchPtr>(workspace.getElement(sourceBatchName));
                bool isAlignedBatch = (sourceBatchName == alignedBatchName);
                int count = batch->count();
                for (int i = 0; i < count; ++i) {
                    if (batch->isFrameSelected(i)) {
                        FrameMetadata meta = batch->frameMetadata(i);
                        if (meta.registered) {
                            std::array<double, 6> T_target = meta.transform;
                            int w = meta.sourceWidth;
                            int h = meta.sourceHeight;
                            if (w <= 0 || h <= 0) {
                                // Fallback: read dimensions from the pre-alignment batch if available
                                // so we always pass original un-upscaled source dimensions to autocrop.
                                auto dimBatch = (!isAlignedBatch || !workspace.contains(name))
                                    ? batch
                                    : std::get<ImageBatchPtr>(workspace.getElement(name));
                                auto imgVar = dimBatch->getImage(i);
                                if (std::holds_alternative<GrayscaleImagePtr>(imgVar)) {
                                    auto g = std::get<GrayscaleImagePtr>(imgVar);
                                    if (g) { w = g->width(); h = g->height(); }
                                } else if (std::holds_alternative<RGBImagePtr>(imgVar)) {
                                    auto rgb = std::get<RGBImagePtr>(imgVar);
                                    if (rgb) { w = rgb->width(); h = rgb->height(); }
                                }
                                dimBatch->clearCache(i);
                                if (dimBatch == batch && isAlignedBatch && drizzleScale > 0.0) {
                                    w = static_cast<int>(std::round(w / drizzleScale));
                                    h = static_cast<int>(std::round(h / drizzleScale));
                                }
                            }
                            if (w > 0 && h > 0) {
                                batchFrames.push_back({T_target, w, h});
                            }
                        }
                    }
                }
            }
            allBatchFrameTransforms.push_back(batchFrames);

            std::string finalMasterName = origName + "_stacked";
            if (workspace.contains(finalMasterName)) {
                std::string base = finalMasterName;
                int suffix = 1;
                std::string candidate = base + "_" + std::to_string(suffix);
                while (workspace.contains(candidate)) {
                    suffix++;
                    candidate = base + "_" + std::to_string(suffix);
                }
                finalMasterName = candidate;
            }
            finalMasterNames.push_back(finalMasterName);

            Logger::info("Preprocessing", QString("Stacking final preprocessed master light for batch %1...").arg(QString::fromStdString(name)));
            
            bool scaleAdditive = config.count("light_scale_additive") ? (config.at("light_scale_additive") == "true") : true;
            bool scaleMultiplicative = config.count("light_scale_multiplicative") ? (config.at("light_scale_multiplicative") == "true") : true;
            bool autocrop = config.count("autocrop") ? (config.at("autocrop") == "true") : false;
            bool correctPedestal = config.count("correct_pedestal") ? (config.at("correct_pedestal") == "true") : false;
            bool clampMax = config.count("clamp_max") ? (config.at("clamp_max") == "true") : false;
            bool platesolveStacks = config.count("platesolve_stacks") ? (config.at("platesolve_stacks") == "true") : false;
            bool saveInStacking = !autocrop && !correctPedestal && !clampMax && !platesolveStacks;

            StackingAlgorithm stacker;
            runStep(stacker, {
                {"input_name", alignedBatchName},
                {"output_name", finalMasterName},
                {"visible", openLightMasters ? "true" : "false"},
                {"method", config.count("light_stack_method") ? config.at("light_stack_method") : "average"},
                {"rejection", config.count("light_rejection") ? config.at("light_rejection") : "winsorized"},
                {"sigma_low", config.count("light_sigma_low") ? config.at("light_sigma_low") : "3.0"},
                {"sigma_high", config.count("light_sigma_high") ? config.at("light_sigma_high") : "3.0"},
                {"quantile_low", "0.2"},
                {"quantile_high", "0.2"},
                {"weighting", config.count("light_weight_method") ? config.at("light_weight_method") : "none"},
                {"output_rejection_maps", config.count("light_output_rejection_maps") ? config.at("light_output_rejection_maps") : "false"},
                {"scale_additive", scaleAdditive ? "true" : "false"},
                {"scale_multiplicative", scaleMultiplicative ? "true" : "false"}
            }, [&]() {
                if (!keepIntermediate) {
                    if (workspace.contains(alignedBatchName)) {
                        workspace.unregisterElement(alignedBatchName);
                    }
                    if (workspace.contains(name)) {
                        workspace.unregisterElement(name);
                    }
                    if (workspace.contains(origName) && origName != finalMasterName) {
                        workspace.unregisterElement(origName);
                    }
                }
                if (saveInStacking) {
                    auto masterElem = workspace.getElement(finalMasterName);
                    std::string finalOutPath = outDir + "/" + finalMasterName + ".fits";
                    fits.writeImage(finalOutPath, std::holds_alternative<GrayscaleImagePtr>(masterElem) ? ImageVariant{std::get<GrayscaleImagePtr>(masterElem)} : ImageVariant{std::get<RGBImagePtr>(masterElem)});
                    Logger::info("Preprocessing", QString("Saved final stacked master light to: %1").arg(QString::fromStdString(finalOutPath)));
                }
            });
        }

        bool autocrop = config.count("autocrop") ? (config.at("autocrop") == "true") : false;
        bool correctPedestal = config.count("correct_pedestal") ? (config.at("correct_pedestal") == "true") : false;
        bool clampMax = config.count("clamp_max") ? (config.at("clamp_max") == "true") : false;
        bool platesolveStacks = config.count("platesolve_stacks") ? (config.at("platesolve_stacks") == "true") : false;
        std::string autocropInterpMethod = config.count("interpolation_method") ? config.at("interpolation_method") : "drizzle";

        auto toWorkspaceElement = [](const ImageVariant& var) -> WorkspaceElement {
            if (std::holds_alternative<GrayscaleImagePtr>(var)) {
                return std::get<GrayscaleImagePtr>(var);
            } else if (std::holds_alternative<RGBImagePtr>(var)) {
                return std::get<RGBImagePtr>(var);
            }
            return WorkspaceElement();
        };

        auto toImageVariant = [](const WorkspaceElement& elem) -> ImageVariant {
            if (std::holds_alternative<GrayscaleImagePtr>(elem)) {
                return std::get<GrayscaleImagePtr>(elem);
            } else if (std::holds_alternative<RGBImagePtr>(elem)) {
                return std::get<RGBImagePtr>(elem);
            }
            return ImageVariant();
        };

        // 4. Autocrop Phase
        if (autocrop) {
            if (alignMutually) {
                if (m_cancelCallback && m_cancelCallback()) {
                    throw std::runtime_error("Preprocessing cancelled by user.");
                }
                if (m_stepCallback) {
                    m_stepCallback(currentStepIndex, 0, 0.0, false, false, false);
                }
                stepTimer.start();

                try {
                    std::vector<ImageOperations::FrameTransformInfo> allFrames;
                    int targetW = 0;
                    int targetH = 0;

                    for (size_t k = 0; k < currentBatchNames.size(); ++k) {
                        if (k < allBatchFrameTransforms.size()) {
                            for (const auto& ft : allBatchFrameTransforms[k]) {
                                allFrames.push_back(ft);
                            }
                        }

                        if (targetW == 0 && targetH == 0 && k < finalMasterNames.size() && workspace.contains(finalMasterNames[k])) {
                            auto masterElem = workspace.getElement(finalMasterNames[k]);
                            if (std::holds_alternative<GrayscaleImagePtr>(masterElem)) {
                                targetW = std::get<GrayscaleImagePtr>(masterElem)->width();
                                targetH = std::get<GrayscaleImagePtr>(masterElem)->height();
                            } else if (std::holds_alternative<RGBImagePtr>(masterElem)) {
                                targetW = std::get<RGBImagePtr>(masterElem)->width();
                                targetH = std::get<RGBImagePtr>(masterElem)->height();
                            }
                        }
                    }

                    QRect cropRect = ImageOperations::findLargestBoundingRectangle(allFrames, targetW, targetH, drizzleScale, autocropInterpMethod);

                    bool performCrop = (cropRect.width() > 0 && cropRect.height() > 0 &&
                                        (cropRect.width() < targetW || cropRect.height() < targetH || cropRect.x() > 0 || cropRect.y() > 0));

                    if (performCrop) {
                        Logger::info("Preprocessing", QString("Autocrop (mutually aligned): Crop rectangle (%1, %2, %3x%4) out of target (%5x%6), keeping %7% area")
                                     .arg(cropRect.x()).arg(cropRect.y()).arg(cropRect.width()).arg(cropRect.height())
                                     .arg(targetW).arg(targetH)
                                     .arg(QString::number(100.0 * (cropRect.width() * cropRect.height()) / (targetW * targetH), 'f', 1)));

                        for (const auto& masterName : finalMasterNames) {
                            if (workspace.contains(masterName)) {
                                auto masterElem = workspace.getElement(masterName);
                                auto croppedVar = ImageOperations::crop(toImageVariant(masterElem), cropRect);
                                workspace.registerElement(masterName, toWorkspaceElement(croppedVar), openLightMasters);

                                if (!correctPedestal && !clampMax && !platesolveStacks) {
                                    std::string finalOutPath = outDir + "/" + masterName + ".fits";
                                    fits.writeImage(finalOutPath, croppedVar);
                                    Logger::info("Preprocessing", QString("Saved autocropped stacked master light to: %1").arg(QString::fromStdString(finalOutPath)));
                                }
                            }
                        }
                    } else {
                        Logger::info("Preprocessing", "Autocrop (mutually aligned): Full frame is covered across all stacks, no crop needed.");
                        if (!correctPedestal && !clampMax && !platesolveStacks) {
                            for (const auto& masterName : finalMasterNames) {
                                if (workspace.contains(masterName)) {
                                    auto masterElem = workspace.getElement(masterName);
                                    std::string finalOutPath = outDir + "/" + masterName + ".fits";
                                    fits.writeImage(finalOutPath, toImageVariant(masterElem));
                                    Logger::info("Preprocessing", QString("Saved stacked master light to: %1").arg(QString::fromStdString(finalOutPath)));
                                }
                            }
                        }
                    }

                    if (m_stepCallback) {
                        m_stepCallback(currentStepIndex, 100, stepTimer.elapsed() / 1000.0, true, true, false);
                    }
                    if (progress) {
                        progress((currentStepIndex + 1) * 100 / totalSteps);
                    }
                    currentStepIndex++;
                } catch (...) {
                    if (m_stepCallback) {
                        m_stepCallback(currentStepIndex, 100, stepTimer.elapsed() / 1000.0, true, false, false);
                    }
                    throw;
                }
            } else {
                for (size_t k = 0; k < currentBatchNames.size(); ++k) {
                    if (m_cancelCallback && m_cancelCallback()) {
                        throw std::runtime_error("Preprocessing cancelled by user.");
                    }
                    if (m_stepCallback) {
                        m_stepCallback(currentStepIndex, 0, 0.0, false, false, false);
                    }
                    stepTimer.start();

                    try {
                        std::string masterName = finalMasterNames[k];

                        std::vector<ImageOperations::FrameTransformInfo> stackFrames;
                        if (k < allBatchFrameTransforms.size()) {
                            stackFrames = allBatchFrameTransforms[k];
                        }
                        int targetW = 0;
                        int targetH = 0;

                        if (workspace.contains(masterName)) {
                            auto masterElem = workspace.getElement(masterName);
                            if (std::holds_alternative<GrayscaleImagePtr>(masterElem)) {
                                targetW = std::get<GrayscaleImagePtr>(masterElem)->width();
                                targetH = std::get<GrayscaleImagePtr>(masterElem)->height();
                            } else if (std::holds_alternative<RGBImagePtr>(masterElem)) {
                                targetW = std::get<RGBImagePtr>(masterElem)->width();
                                targetH = std::get<RGBImagePtr>(masterElem)->height();
                            }
                        }

                        QRect cropRect = ImageOperations::findLargestBoundingRectangle(stackFrames, targetW, targetH, drizzleScale, autocropInterpMethod);

                        bool performCrop = (cropRect.width() > 0 && cropRect.height() > 0 &&
                                            (cropRect.width() < targetW || cropRect.height() < targetH || cropRect.x() > 0 || cropRect.y() > 0));

                        if (performCrop && workspace.contains(masterName)) {
                            Logger::info("Preprocessing", QString("Autocrop (%1): Crop rectangle (%2, %3, %4x%5) out of target (%6x%7), keeping %8% area")
                                         .arg(QString::fromStdString(masterName))
                                         .arg(cropRect.x()).arg(cropRect.y()).arg(cropRect.width()).arg(cropRect.height())
                                         .arg(targetW).arg(targetH)
                                         .arg(QString::number(100.0 * (cropRect.width() * cropRect.height()) / (targetW * targetH), 'f', 1)));

                            auto masterElem = workspace.getElement(masterName);
                            auto croppedVar = ImageOperations::crop(toImageVariant(masterElem), cropRect);
                            workspace.registerElement(masterName, toWorkspaceElement(croppedVar), openLightMasters);

                            if (!correctPedestal && !clampMax && !platesolveStacks) {
                                std::string finalOutPath = outDir + "/" + masterName + ".fits";
                                fits.writeImage(finalOutPath, croppedVar);
                                Logger::info("Preprocessing", QString("Saved autocropped stacked master light to: %1").arg(QString::fromStdString(finalOutPath)));
                            }
                        } else {
                            Logger::info("Preprocessing", QString("Autocrop (%1): Full frame is covered, no crop needed.").arg(QString::fromStdString(masterName)));
                            if (!correctPedestal && !clampMax && !platesolveStacks && workspace.contains(masterName)) {
                                auto masterElem = workspace.getElement(masterName);
                                std::string finalOutPath = outDir + "/" + masterName + ".fits";
                                fits.writeImage(finalOutPath, toImageVariant(masterElem));
                                Logger::info("Preprocessing", QString("Saved stacked master light to: %1").arg(QString::fromStdString(finalOutPath)));
                            }
                        }

                        if (m_stepCallback) {
                            m_stepCallback(currentStepIndex, 100, stepTimer.elapsed() / 1000.0, true, true, false);
                        }
                        if (progress) {
                            progress((currentStepIndex + 1) * 100 / totalSteps);
                        }
                        currentStepIndex++;
                    } catch (...) {
                        if (m_stepCallback) {
                            m_stepCallback(currentStepIndex, 100, stepTimer.elapsed() / 1000.0, true, false, false);
                        }
                        throw;
                    }
                }
            }
        }

        // 5. Pedestal / Clamp Max Phase
        if (correctPedestal || clampMax) {
            for (const auto& finalMasterName : finalMasterNames) {
                if (m_cancelCallback && m_cancelCallback()) {
                    throw std::runtime_error("Preprocessing cancelled by user.");
                }
                if (m_stepCallback) {
                    m_stepCallback(currentStepIndex, 0, 0.0, false, false, false);
                }
                stepTimer.start();
                try {
                    auto masterElem = workspace.getElement(finalMasterName);
                    std::vector<ImageBuffer*> buffers;
                    if (std::holds_alternative<GrayscaleImagePtr>(masterElem)) {
                        buffers.push_back(std::get<GrayscaleImagePtr>(masterElem)->buffer().get());
                    } else if (std::holds_alternative<RGBImagePtr>(masterElem)) {
                        auto rgb = std::get<RGBImagePtr>(masterElem);
                        buffers.push_back(rgb->r()->buffer().get());
                        buffers.push_back(rgb->g()->buffer().get());
                        buffers.push_back(rgb->b()->buffer().get());
                    }

                    if (correctPedestal) {
                        float globalMin = std::numeric_limits<float>::max();
                        for (auto* buf : buffers) {
                            float* data = buf->data();
                            int n = buf->width() * buf->height();
                            for (int i = 0; i < n; ++i) {
                                float val = data[i];
                                if (!std::isnan(val) && val < globalMin) {
                                    globalMin = val;
                                }
                            }
                        }

                        if (globalMin < 0.0f) {
                            float addOffset = -globalMin;
                            Logger::info("Preprocessing", QString("Correcting pedestal for '%1': adding %2 (negative minimum offset)")
                                         .arg(QString::fromStdString(finalMasterName)).arg(addOffset));
                            for (auto* buf : buffers) {
                                float* data = buf->data();
                                int n = buf->width() * buf->height();
                                #pragma omp parallel for
                                for (int i = 0; i < n; ++i) {
                                    if (!std::isnan(data[i])) {
                                        data[i] += addOffset;
                                    }
                                }
                            }
                        }
                    }

                    if (clampMax) {
                        Logger::info("Preprocessing", QString("Clamping maximum values to 1.0 for '%1'")
                                     .arg(QString::fromStdString(finalMasterName)));
                        for (auto* buf : buffers) {
                            float* data = buf->data();
                            int n = buf->width() * buf->height();
                            #pragma omp parallel for
                            for (int i = 0; i < n; ++i) {
                                if (!std::isnan(data[i]) && data[i] > 1.0f) {
                                    data[i] = 1.0f;
                                }
                            }
                        }
                    }

                    if (!platesolveStacks) {
                        std::string finalOutPath = outDir + "/" + finalMasterName + ".fits";
                        fits.writeImage(finalOutPath, std::holds_alternative<GrayscaleImagePtr>(masterElem) ? ImageVariant{std::get<GrayscaleImagePtr>(masterElem)} : ImageVariant{std::get<RGBImagePtr>(masterElem)});
                        Logger::info("Preprocessing", QString("Saved final stacked master light to: %1").arg(QString::fromStdString(finalOutPath)));
                    }

                    if (m_stepCallback) {
                        m_stepCallback(currentStepIndex, 100, stepTimer.elapsed() / 1000.0, true, true, false);
                    }
                    if (progress) {
                        progress((currentStepIndex + 1) * 100 / totalSteps);
                    }
                    currentStepIndex++;
                } catch (...) {
                    if (m_stepCallback) {
                        m_stepCallback(currentStepIndex, 100, stepTimer.elapsed() / 1000.0, true, false, false);
                    }
                    throw;
                }
            }
        }

        // 6. Platesolve Phase
        if (platesolveStacks) {
            for (const auto& finalMasterName : finalMasterNames) {
                Logger::info("Preprocessing", QString("Platesolving stacked master '%1'...").arg(QString::fromStdString(finalMasterName)));
                bool blindSolve = config.count("platesolve_blind") ? (config.at("platesolve_blind") == "true") : true;
                std::string raHint = blindSolve ? "-1.0" : (config.count("platesolve_ra_hint") ? config.at("platesolve_ra_hint") : "-1.0");
                std::string decHint = blindSolve ? "-99.0" : (config.count("platesolve_dec_hint") ? config.at("platesolve_dec_hint") : "-99.0");

                PlatesolveAlgorithm solverAlg;
                runStep(solverAlg, {
                    {"input_name", finalMasterName},
                    {"solver", config.count("platesolve_solver") ? config.at("platesolve_solver") : "astap"},
                    {"ra_hint", raHint},
                    {"dec_hint", decHint},
                    {"focal_length", config.count("platesolve_focal_length") ? config.at("platesolve_focal_length") : "0.0"},
                    {"pixel_size", config.count("platesolve_pixel_size") ? config.at("platesolve_pixel_size") : "0.0"}
                }, [&]() {
                    auto masterElem = workspace.getElement(finalMasterName);
                    std::string finalOutPath = outDir + "/" + finalMasterName + ".fits";
                    fits.writeImage(finalOutPath, std::holds_alternative<GrayscaleImagePtr>(masterElem) ? ImageVariant{std::get<GrayscaleImagePtr>(masterElem)} : ImageVariant{std::get<RGBImagePtr>(masterElem)});
                    Logger::info("Preprocessing", QString("Saved final stacked master light to: %1").arg(QString::fromStdString(finalOutPath)));
                });
            }
        }
    }
}

std::vector<std::string> PreprocessingPipeline::getPlannedSteps(const std::map<std::string, std::string>& config) {
    std::string stage = config.count("stage") ? config.at("stage") : "calibrate_register";
    std::vector<std::string> steps;

    if (stage == "calibrate_register") {
        double expTolerance = config.count("exp_tolerance") ? std::stod(config.at("exp_tolerance")) : 0.5;
        bool debayer = config.count("debayer") ? (config.at("debayer") == "true") : false;
        bool cfaDrizzle = config.count("cfa_drizzle") ? (config.at("cfa_drizzle") == "true") : false;

        std::vector<std::string> biasFiles = splitString(config.count("bias_files") ? config.at("bias_files") : "", ';');
        std::vector<std::string> darkFiles = splitString(config.count("dark_files") ? config.at("dark_files") : "", ';');
        std::vector<std::string> flatFiles = splitString(config.count("flat_files") ? config.at("flat_files") : "", ';');
        std::vector<std::string> lightFiles = splitString(config.count("light_files") ? config.at("light_files") : "", ';');

        std::vector<PreprocessingGroup> groups = groupFiles(biasFiles, darkFiles, flatFiles, lightFiles, expTolerance);

        std::string outPrefix = config.count("out_prefix") ? config.at("out_prefix") : "";
        if (!outPrefix.empty() && outPrefix.back() != '_') {
            outPrefix += "_";
        }

        // Analyze staged groups for naming compression
        bool hasMultipleBinnings = false;
        bool hasMultipleResolutions = false;
        bool hasMultipleGains = false;
        std::map<std::string, std::set<double>> filterGains;

        if (!groups.empty()) {
            int firstBinX = groups[0].binningX;
            int firstBinY = groups[0].binningY;
            int firstW = groups[0].width;
            int firstH = groups[0].height;
            std::set<double> allGains;
            
            for (const auto& g : groups) {
                if (g.binningX != firstBinX || g.binningY != firstBinY) hasMultipleBinnings = true;
                if (g.width != firstW || g.height != firstH) hasMultipleResolutions = true;
                if (g.hasGain) {
                    allGains.insert(g.gain);
                    filterGains[g.filter].insert(g.gain);
                }
            }
            hasMultipleGains = (allGains.size() > 1);
        }

        auto hasMultipleGainsForFilter = [&](const std::string& filter) -> bool {
            if (filterGains.count(filter)) {
                return filterGains[filter].size() > 1;
            }
            return false;
        };

        auto getShortNameKey = [&](const PreprocessingGroup& g, bool includeFilter, bool includeExposure) {
            std::string key = "";
            if (hasMultipleBinnings) {
                key += std::to_string(g.binningX) + "x" + std::to_string(g.binningY);
            }
            if (hasMultipleResolutions) {
                if (!key.empty()) key += "_";
                key += std::to_string(g.width) + "x" + std::to_string(g.height);
            }
            
            bool showGain = false;
            if (g.filter != "None") {
                showGain = hasMultipleGainsForFilter(g.filter);
            } else {
                showGain = hasMultipleGains;
            }
            
            if (g.hasGain && showGain) {
                if (!key.empty()) key += "_";
                key += "g" + std::to_string(static_cast<int>(g.gain));
            }
            if (includeFilter && g.filter != "None") {
                if (!key.empty()) key += "_";
                key += g.filter;
            }
            if (includeExposure) {
                if (!key.empty()) key += "_";
                if (g.exposure < 1.0) {
                    key += std::to_string(static_cast<int>(std::round(g.exposure * 1000.0))) + "ms";
                } else {
                    key += std::to_string(static_cast<int>(std::round(g.exposure))) + "s";
                }
            }
            return key;
        };

        // 1. Stack (or Load) Biases
        for (const auto& g : groups) {
            if (g.type == "Bias") {
                std::string shortKey = getShortNameKey(g, false, false);
                std::string masterName = outPrefix + "master_bias" + (shortKey.empty() ? "" : "_" + shortKey);
                steps.push_back((g.isMaster && g.filepaths.size() == 1 ? "Load " : "Stack ") + masterName);
            }
        }
        // 2. Stack (or Load) Darks
        for (const auto& g : groups) {
            if (g.type == "Dark") {
                std::string shortKey = getShortNameKey(g, false, true);
                std::string masterName = outPrefix + "master_dark" + (shortKey.empty() ? "" : "_" + shortKey);
                steps.push_back((g.isMaster && g.filepaths.size() == 1 ? "Load " : "Stack ") + masterName);
            }
        }
        // 3. Stack (or Load) Flats
        for (const auto& g : groups) {
            if (g.type == "Flat") {
                std::string shortKey = getShortNameKey(g, true, false);
                std::string masterName = outPrefix + "master_flat" + (shortKey.empty() ? "" : "_" + shortKey);
                if (g.isMaster && g.filepaths.size() == 1) {
                    steps.push_back("Load " + masterName);
                } else {
                    steps.push_back("Calibrate Flats -> " + masterName);
                    steps.push_back("Stack " + masterName);
                }
            }
        }
        // 4. Calibrate & Register Lights
        for (const auto& g : groups) {
            if (g.type == "Light") {
                std::string finalBatchName = outPrefix + "preprocessed_lights_" + g.filter;
                steps.push_back("Calibrate Lights -> " + finalBatchName);
                if (debayer && !cfaDrizzle) {
                    steps.push_back("Debayer Lights -> " + finalBatchName);
                }
                steps.push_back("Star Finding -> " + finalBatchName);
                steps.push_back("Register Lights -> " + finalBatchName);
            }
        }
    } else if (stage == "align_stack") {
        std::vector<std::string> batchNames = splitString(config.count("registered_light_batch_name") ? config.at("registered_light_batch_name") : "", ';');
        bool runBGE = config.count("run_bge") ? (config.at("run_bge") == "true") : true;
        bool alignMutually = config.count("align_mutually") ? (config.at("align_mutually") == "true") : true;

        std::vector<std::string> filters;
        for (const auto& name : batchNames) {
            std::string filter = name;
            size_t pos = filter.find("preprocessed_lights_");
            if (pos != std::string::npos) {
                filter = filter.substr(pos + 20);
            }
            filters.push_back(filter);
        }

        // 1. Finalize Registration
        steps.push_back("Finalize Registration");
        
        // 1.5 Background Normalization
        if (runBGE) {
            for (const auto& filter : filters) {
                steps.push_back("Background Normalization " + filter);
            }
        }

        // 3. Align, Stack, Autocrop, Postprocess, and Platesolve
        bool autocrop = config.count("autocrop") ? (config.at("autocrop") == "true") : false;
        bool correctPedestal = config.count("correct_pedestal") ? (config.at("correct_pedestal") == "true") : false;
        bool clampMax = config.count("clamp_max") ? (config.at("clamp_max") == "true") : false;
        bool platesolveStacks = config.count("platesolve_stacks") ? (config.at("platesolve_stacks") == "true") : false;
        std::string autocropInterpMethod = config.count("interpolation_method") ? config.at("interpolation_method") : "drizzle";

        for (const auto& filter : filters) {
            steps.push_back("Align " + filter + " Frames");
            steps.push_back("Stack " + filter + " Frames");
        }
        if (autocrop) {
            if (alignMutually) {
                steps.push_back("Autocrop Stacks");
            } else {
                for (const auto& filter : filters) {
                    steps.push_back("Autocrop " + filter);
                }
            }
        }
        if (correctPedestal || clampMax) {
            for (const auto& filter : filters) {
                steps.push_back("Postprocess " + filter);
            }
        }
        if (platesolveStacks) {
            for (const auto& filter : filters) {
                steps.push_back("Platesolve " + filter);
            }
        }
    }

    return steps;
}

void PreprocessingPipeline::relocateBatchFiles(WorkspaceRegistry& workspace,
                                               const std::string& batchName,
                                               const std::string& subDirName,
                                               const std::string& outDir,
                                               bool moveInsteadOfCopy) {
    if (!workspace.contains(batchName)) return;
    auto batch = std::get<ImageBatchPtr>(workspace.getElement(batchName));
    
    QDir baseDir(QString::fromStdString(outDir));
    QDir targetDir(baseDir.absoluteFilePath(QString::fromStdString(subDirName)));
    if (!targetDir.exists()) {
        targetDir.mkpath(".");
    }
    
    std::set<std::string> processedOldPaths;
    for (int i = 0; i < batch->count(); ++i) {
        std::string oldPath = batch->frameFilepath(i);
        if (oldPath.empty()) continue;
        
        QFileInfo oldInfo(QString::fromStdString(oldPath));
        if (oldInfo.absolutePath() == targetDir.absolutePath()) {
            processedOldPaths.insert(oldPath);
            continue;
        }

        QString newPath = targetDir.absoluteFilePath(oldInfo.fileName());
        std::string newPathStr = newPath.toStdString();
        
        if (processedOldPaths.count(oldPath)) {
            batch->setFrameFilepath(i, newPathStr);
            batch->setFrameLoader(i, [newPathStr]() { return ImageReader::readImageAuto(newPathStr); });
            continue;
        }
        processedOldPaths.insert(oldPath);
        
        if (moveInsteadOfCopy) {
            if (QFile::rename(QString::fromStdString(oldPath), newPath)) {
                batch->setFrameFilepath(i, newPathStr);
                batch->setFrameLoader(i, [newPathStr]() { return ImageReader::readImageAuto(newPathStr); });
            } else {
                if (QFile::exists(newPath)) {
                    QFile::remove(newPath);
                }
                if (QFile::rename(QString::fromStdString(oldPath), newPath)) {
                    batch->setFrameFilepath(i, newPathStr);
                    batch->setFrameLoader(i, [newPathStr]() { return ImageReader::readImageAuto(newPathStr); });
                } else if (QFile::copy(QString::fromStdString(oldPath), newPath)) {
                    QFile::remove(QString::fromStdString(oldPath));
                    batch->setFrameFilepath(i, newPathStr);
                    batch->setFrameLoader(i, [newPathStr]() { return ImageReader::readImageAuto(newPathStr); });
                }
            }
        } else {
            if (QFile::exists(newPath)) {
                QFile::remove(newPath);
            }
            if (QFile::copy(QString::fromStdString(oldPath), newPath)) {
                batch->setFrameFilepath(i, newPathStr);
                batch->setFrameLoader(i, [newPathStr]() { return ImageReader::readImageAuto(newPathStr); });
            }
        }
    }
}

} // namespace blastro

