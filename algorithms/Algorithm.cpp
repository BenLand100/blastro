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

#include "algorithms/Algorithm.h"
#include "algorithms/ImageOperations.h"
#include "core/MaskUtils.h"
#include "algorithms/AlignAlgorithm.h"
#include "algorithms/BackgroundExtractionAlgorithm.h"
#include "algorithms/CalibrationAlgorithm.h"
#include "algorithms/ColorCalibrationAlgorithm.h"
#include "algorithms/DebayerAlgorithm.h"
#include "algorithms/PixelMathAlgorithm.h"
#include "algorithms/PlatesolveAlgorithm.h"
#include "algorithms/RcAstroAlgorithm.h"
#include "algorithms/StarNetAlgorithm.h"
#include "algorithms/GraXpertAlgorithm.h"
#include "algorithms/SCNRAlgorithm.h"
#include "algorithms/ChannelOperationsAlgorithm.h"
#include "algorithms/RangeMaskAlgorithm.h"
#include "algorithms/FrameAlignmentAlgorithm.h"
#include "algorithms/RegisterAlgorithm.h"
#include "algorithms/StackingAlgorithm.h"
#include "algorithms/StarFindingAlgorithm.h"
#include "algorithms/StretchingAlgorithmWrapper.h"

namespace blastro {

static std::string canonicalAlgorithmName(const std::string& name) {
    if (name == "Color Calibration" || name == "ColorCalibration") return "ColorCalibration";
    if (name == "CliPlugin") return "RcAstro";
    return name;
}

ParameterSchema Algorithm::parameterSchema() const {
    return schemaForName(name());
}

bool Algorithm::validateConfig(const std::map<std::string, std::string>& config,
                               std::string* errorOut) const {
    return parameterSchema().validate(config, errorOut);
}

void Algorithm::executeWithMask(WorkspaceRegistry& workspace,
                                const std::map<std::string, std::string>& config,
                                ProgressCallback progress) {
    std::string targetName;
    if (auto it = config.find("target"); it != config.end() && !it->second.empty()) {
        targetName = it->second;
    } else if (auto it = config.find("input_name"); it != config.end() && !it->second.empty()) {
        targetName = it->second;
    }
    std::string outName;
    if (auto it = config.find("output_name"); it != config.end()) {
        outName = it->second;
    }

    const bool isInPlace = (!targetName.empty() && (outName.empty() || outName == targetName));
    std::string maskTarget = isInPlace ? targetName : "";
    if (maskTarget.empty() && targetName.empty() && !outName.empty() &&
        workspace.contains(outName) && workspace.hasMask(outName)) {
        maskTarget = outName;
    }

    ImageVariant preOpClone;
    GrayscaleImagePtr maskImg;
    std::optional<MaskAttachment> savedAtt;
    bool maskInverted = false;
    bool shouldBlend = false;

    if (supportsMask() && !maskTarget.empty() && workspace.contains(maskTarget)) {
        auto att = workspace.getMaskAttachment(maskTarget);
        if (att && att->enabled) {
            maskImg = workspace.getMaskImage(maskTarget);
            if (maskImg) {
                WorkspaceElement elem = workspace.getElement(maskTarget);
                if (std::holds_alternative<GrayscaleImagePtr>(elem)) {
                    preOpClone = ImageOperations::cloneImageVariant(std::get<GrayscaleImagePtr>(elem));
                    savedAtt = att;
                    maskInverted = att->inverted;
                    shouldBlend = true;
                } else if (std::holds_alternative<RGBImagePtr>(elem)) {
                    preOpClone = ImageOperations::cloneImageVariant(std::get<RGBImagePtr>(elem));
                    savedAtt = att;
                    maskInverted = att->inverted;
                    shouldBlend = true;
                }
            }
        }
    }

    execute(workspace, config, progress);

    if (shouldBlend && workspace.contains(maskTarget)) {
        WorkspaceElement postElem = workspace.getElement(maskTarget);
        ImageVariant postVar;
        if (std::holds_alternative<GrayscaleImagePtr>(postElem)) {
            postVar = std::get<GrayscaleImagePtr>(postElem);
        } else if (std::holds_alternative<RGBImagePtr>(postElem)) {
            postVar = std::get<RGBImagePtr>(postElem);
        }
        if (postVar.index() == preOpClone.index() && MaskUtils::dimensionsMatch(postVar, maskImg)) {
            MaskUtils::blendImageWithMask(preOpClone, postVar, maskImg, maskInverted);
            if (savedAtt && !workspace.hasMask(maskTarget)) {
                workspace.setMask(maskTarget, savedAtt->maskName, savedAtt->inverted, savedAtt->visible, savedAtt->enabled);
            }
        }
    }
}

std::unique_ptr<Algorithm> Algorithm::createByName(const std::string& name) {
    std::string canon = canonicalAlgorithmName(name);
    if (canon == "PixelMath") return std::make_unique<PixelMathAlgorithm>();
    if (canon == "Stacking") return std::make_unique<StackingAlgorithm>();
    if (canon == "Calibration") return std::make_unique<CalibrationAlgorithm>();
    if (canon == "Debayer") return std::make_unique<DebayerAlgorithm>();
    if (canon == "StarFinding") return std::make_unique<StarFindingAlgorithm>();
    if (canon == "Register") return std::make_unique<RegisterAlgorithm>();
    if (canon == "Align") return std::make_unique<AlignAlgorithm>();
    if (canon == "BackgroundExtraction") return std::make_unique<BackgroundExtractionAlgorithm>();
    if (canon == "Stretching") return std::make_unique<StretchingAlgorithmWrapper>();
    if (canon == "Platesolve") return std::make_unique<PlatesolveAlgorithm>();
    if (canon == "ColorCalibration") return std::make_unique<ColorCalibrationAlgorithm>();
    if (canon == "RcAstro") return std::make_unique<RcAstroAlgorithm>();
    if (canon == "StarNet") return std::make_unique<StarNetAlgorithm>();
    if (canon == "GraXpert") return std::make_unique<GraXpertAlgorithm>();
    if (canon == "SCNR") return std::make_unique<SCNRAlgorithm>();
    if (canon == "ChannelOperations") return std::make_unique<ChannelOperationsAlgorithm>();
    if (canon == "RangeMask") return std::make_unique<RangeMaskAlgorithm>();
    if (canon == "FrameAlignment") return std::make_unique<FrameAlignmentAlgorithm>();
    return nullptr;
}

std::vector<std::string> Algorithm::registeredNames() {
    return {
        "Calibration",
        "Debayer",
        "StarFinding",
        "Register",
        "Align",
        "Stacking",
        "BackgroundExtraction",
        "Stretching",
        "ColorCalibration",
        "SCNR",
        "ChannelOperations",
        "RangeMask",
        "FrameAlignment",
        "Platesolve",
        "PixelMath",
        "RcAstro",
        "StarNet",
        "GraXpert"
    };
}

ParameterSchema Algorithm::schemaForName(const std::string& name) {
    using P = ParameterDef;
    std::string canon = canonicalAlgorithmName(name);

    if (canon == "Calibration") {
        return ParameterSchema("Calibration", "Subtracts Master Bias/Dark, applies optional dark-based cosmetic correction, and divides by Master Flat.", {
            P::makeWorkspaceRef("input_name", "Input", true, "Input image or batch name."),
            P::makeWorkspaceRef("output_name", "Output", true, "Output image or batch name."),
            P::makeWorkspaceRef("bias_name", "Master Bias", false, "Optional master bias image."),
            P::makeWorkspaceRef("dark_name", "Master Dark", false, "Optional master dark image."),
            P::makeWorkspaceRef("flat_name", "Master Flat", false, "Optional master flat image."),
            P::makeBool("cosmetic_correction", "Dark Cosmetic Correction", true, "Detect hot/cold pixels from Master Dark and replace them via neighbor median."),
            P::makeDouble("hot_sigma", "Hot Pixel Sigma", 5.0, true, 0.0, true, 50.0, "Hot pixel threshold in sigma above local dark background (0 disables)."),
            P::makeDouble("cold_sigma", "Cold Pixel Sigma", 5.0, true, 0.0, true, 50.0, "Cold pixel threshold in sigma below local dark background (0 disables)."),
            P::makeEnum("cosmetic_cfa", "Cosmetic CFA Mode", "auto", {"auto", "true", "false"}, "Neighbor sampling mode (auto detects BAYERPAT; true forces stride-2 CFA; false forces mono)."),
            P::makeInt("threads", "Threads", -1, true, -1, true, 128, "OpenMP thread count (-1 = Preferences default).")
        });
    }

    if (canon == "Debayer") {
        return ParameterSchema("Debayer", "Converts raw Bayer CFA images or batches into RGB.", {
            P::makeWorkspaceRef("input_name", "Input", true, "Input CFA image or batch name."),
            P::makeWorkspaceRef("output_name", "Output", true, "Output RGB image or batch name."),
            P::makeEnum("pattern", "Bayer Pattern", "RGGB", {"RGGB", "BGGR", "GRBG", "GBRG"}, "CFA Bayer matrix pattern."),
            P::makeEnum("method", "Debayer Method", "bilinear", {"bilinear", "vng", "superpixel"}, "Demosaicing algorithm."),
            P::makeBool("green_equalize", "Green Equalize", false, "Equalize G1 and G2 sub-channels before demosaicing."),
            P::makeInt("threads", "Threads", -1, true, -1, true, 128, "OpenMP thread count (-1 = default).")
        });
    }

    if (canon == "StarFinding") {
        return ParameterSchema("StarFinding", "Detects and refines stellar centroids, FWHM, and SNR.", {
            P::makeWorkspaceRef("input_name", "Input", true, "Input image or batch name."),
            P::makeEnum("detection_method", "Detection Method", "adaptive", {"adaptive", "global"}, "Background thresholding strategy."),
            P::makeDouble("snr_min", "Min SNR", 4.0, true, 0.5, true, 1000.0, "Minimum star signal-to-noise ratio."),
            P::makeDouble("min_fwhm", "Min FWHM", 1.5, true, 0.5, true, 50.0, "Minimum star FWHM in pixels."),
            P::makeInt("max_stars", "Max Stars", 10000, true, 10, true, 100000, "Maximum candidate stars detected."),
            P::makeInt("max_refined_stars", "Max Refined Stars", 250, true, 5, true, 10000, "Maximum stars refined with Moffat/Gaussian PSF."),
            P::makeDouble("max_eccentricity", "Max Eccentricity", 0.9, true, 0.0, true, 1.0, "Maximum allowed star eccentricity."),
            P::makeInt("threads", "Threads", -1, true, -1, true, 128, "OpenMP thread count (-1 = default).")
        });
    }

    if (canon == "Register") {
        return ParameterSchema("Register", "Computes per-frame alignment transforms via star constellation matching.", {
            P::makeWorkspaceRef("input_name", "Input", true, "Input batch name."),
            P::makeEnum("reference_strategy", "Reference Strategy", "snr", {"snr", "fwhm", "stars", "manual"}, "Reference frame selection metric."),
            P::makeInt("ref_frame_index", "Reference Frame Index", -1, true, -1, false, 0, "Explicit 0-based reference frame index (-1 = auto)."),
            P::makeInt("max_stars", "Max Stars", 250, true, 10, true, 10000, "Maximum brightest stars used for triangle matching."),
            P::makeDouble("match_tolerance", "Match Tolerance", 1.5, true, 0.1, true, 50.0, "Inlier residual tolerance in pixels."),
            P::makeEnum("transformation_model", "Transform Model", "rigid", {"rigid", "affine"}, "Rigid (shift+rotation) or full 2D affine model."),
            P::makeInt("threads", "Threads", -1, true, -1, true, 128, "OpenMP thread count (-1 = default).")
        });
    }

    if (canon == "Align") {
        return ParameterSchema("Align", "Warps registered batch frames onto a common grid via interpolation or drizzle.", {
            P::makeWorkspaceRef("input_name", "Input", true, "Registered input batch name."),
            P::makeWorkspaceRef("output_name", "Output", true, "Aligned output batch name."),
            P::makeEnum("interpolation_method", "Interpolation", "drizzle", {"drizzle", "cfa_drizzle", "bilinear", "bicubic", "lanczos", "lanczos3", "lanczos4"}, "Resampling kernel."),
            P::makeDouble("drizzle_scale", "Drizzle Scale", 1.0, true, 0.5, true, 4.0, "Output grid scale factor for drizzle."),
            P::makeDouble("drop_shrink", "Drop Shrink", 1.0, true, 0.1, true, 1.0, "Drizzle drop shrink factor (pixfrac)."),
            P::makeBool("cfa_drizzle", "CFA Sparse Drizzle", false, "Drizzle raw un-debayered Bayer CFA frames directly into native R, G, and B channels."),
            P::makeEnum("bayer_pattern", "Bayer Pattern", "RGGB", {"RGGB", "BGGR", "GRBG", "GBRG"}, "CFA Bayer matrix pattern for CFA Sparse Drizzle."),
            P::makeEnum("reference_mode", "Reference Mode", "average_center", {"average_center", "registration", "first", "best", "custom"}, "Canvas reference frame mode."),
            P::makeBool("evict_cache", "Evict Cache", false, "Evict frame buffers from RAM immediately after warping."),
            P::makeInt("threads", "Threads", -1, true, -1, true, 128, "OpenMP thread count (-1 = default).")
        });
    }

    if (canon == "Stacking") {
        return ParameterSchema("Stacking", "Integrates aligned frames with normalization and outlier rejection.", {
            P::makeWorkspaceRef("input_name", "Input", true, "Aligned input batch name."),
            P::makeWorkspaceRef("output_name", "Output", true, "Output stacked master name."),
            P::makeEnum("method", "Integration Method", "average", {"average", "median", "max", "min"}, "Pixel combination operator."),
            P::makeEnum("weighting", "Quality Weighting", "none", {"none", "psf_signal", "snr", "fwhm", "noise"}, "Per-frame subframe quality weighting."),
            P::makeEnum("rejection", "Rejection Method", "winsorized_sigma", {"none", "sigma", "winsorized_sigma", "quantile"}, "Outlier pixel rejection method."),
            P::makeDouble("sigma_low", "Sigma Low", 2.5, true, 0.1, true, 20.0, "Lower sigma clipping threshold."),
            P::makeDouble("sigma_high", "Sigma High", 2.5, true, 0.1, true, 20.0, "Upper sigma clipping threshold."),
            P::makeDouble("quantile_low", "Quantile Low", 0.1, true, 0.0, true, 0.49, "Lower quantile rejection fraction."),
            P::makeDouble("quantile_high", "Quantile High", 0.1, true, 0.0, true, 0.49, "Upper quantile rejection fraction."),
            P::makeBool("output_rejection_maps", "Output Rejection Maps", false, "Register per-pixel low/high rejection fraction maps in the workspace."),
            P::makeEnum("stacking_mode", "Memory Mode", "chunked", {"chunked", "ram", "full"}, "Chunked patch stacking vs full RAM stacking."),
            P::makeInt("patch_size", "Patch Size", 1024, true, 2, true, 16384, "Tile dimension in pixels for chunked mode."),
            P::makeEnum("normalization", "Normalization", "none", {"none", "additive", "additive_scaling", "multiplicative"}, "Per-frame normalization before stacking: none (bias/dark), additive (median offset), additive_scaling (median + Sn scale for lights), or multiplicative (proportional median scale for flats)."),
            P::makeInt("threads", "Threads", -1, true, -1, true, 128, "OpenMP thread count (-1 = default).")
        });
    }

    if (canon == "BackgroundExtraction") {
        return ParameterSchema("BackgroundExtraction", "Models and removes smooth sky gradients using Polynomial or RBF surfaces (Subtraction or Division).", {
            P::makeWorkspaceRef("input_name", "Input", false, "Input image or batch name."),
            P::makeWorkspaceRef("output_name", "Output", false, "Output image or batch name."),
            P::makeEnum("method", "Model Method", "Polynomial", {"Polynomial", "RBF"}, "Background surface model."),
            P::makeEnum("correction_mode", "Correction Mode", "Subtraction", {"Subtraction", "Division"}, "Additive subtraction for sky gradients or multiplicative division for vignetting/flat-field correction."),
            P::makeInt("order", "Polynomial Order", 3, true, 1, true, 6, "2D polynomial degree."),
            P::makeInt("grid_size", "Grid Size", 10, true, 2, true, 64, "Sample grid divisions per axis."),
            P::makeDouble("huber_delta", "Huber Delta", 5.0, true, 0.1, true, 100.0, "Robust Huber IRLS outlier threshold in residual sigma."),
            P::makeDouble("rbf_smoothing", "RBF Smoothing", 0.01, true, 0.0, true, 100.0, "RBF regularization smoothing parameter."),
            P::makeBool("normalize", "Normalize Background", true, "Preserve original median background level after subtraction."),
            P::makeBool("auto_exclude", "Auto Exclude Outliers", true, "Automatically reject sample points on stars/nebulae."),
            P::makeBool("shared_points", "Share Control Points Across Batch", true, "Share control points across all frames in a batch (projected via registration transforms when available)."),
            P::makeDouble("max_deviation", "Max Deviation", 3.0, true, 0.1, true, 50.0, "MAD deviation threshold for auto exclusion."),
            P::makeDouble("max_structure", "Max Structure", 1.5, true, 0.1, true, 50.0, "Local structure threshold for auto exclusion."),
            P::makeInt("threads", "Threads", -1, true, -1, true, 128, "OpenMP thread count (-1 = default).")
        });
    }

    if (canon == "Stretching") {
        return ParameterSchema("Stretching", "Applies non-linear Histogram, GHS, or Automated Stretch.", {
            P::makeWorkspaceRef("input_name", "Input", false, "Input image name."),
            P::makeWorkspaceRef("output_name", "Output", false, "Output image name."),
            P::makeEnum("mode", "Stretch Mode", "ghs", {"ghs", "histogram", "autostretch", "curves"}, "Stretch transformation mode."),
            P::makeBool("color_preserving", "Color Preserving", true, "Preserve RGB chromaticity ratios."),
            P::makeInt("level", "Autostretch Level", 1, true, 0, true, 2, "Autostretch aggressiveness (0=soft, 1=medium, 2=strong)."),
            P::makeBool("linked", "Linked Channels", true, "Link RGB channels during autostretch."),
            P::makeDouble("blackpoint", "Blackpoint", 0.0, true, 0.0, true, 1.0, "Histogram Transformation blackpoint."),
            P::makeDouble("whitepoint", "Whitepoint", 1.0, true, 0.0, true, 1.0, "Histogram Transformation whitepoint."),
            P::makeDouble("midpoint", "Midpoint", 0.5, true, 0.0001, true, 0.9999, "Histogram Transformation midpoint."),
            P::makeDouble("low_point", "Low Point", 0.0, true, 0.0, true, 1.0, "GHS blackpoint."),
            P::makeDouble("high_point", "High Point", 1.0, true, 0.0, true, 1.0, "GHS whitepoint."),
            P::makeDouble("symmetry_point", "Symmetry Point", 0.5, true, 0.0, true, 1.0, "GHS symmetry point (SP)."),
            P::makeDouble("stretch_factor", "Stretch Factor", 3.0, true, 0.0, true, 20.0, "GHS stretch factor (D)."),
            P::makeDouble("shadow_protect", "Shadow Protect", 0.0, true, 0.0, true, 1.0, "GHS shadow protection (LP)."),
            P::makeDouble("highlight_protect", "Highlight Protect", 0.0, true, 0.0, true, 1.0, "GHS highlight protection (HP)."),
            P::makeInt("form", "GHS Form", 1, true, 0, true, 4, "GHS curve form."),
            P::makeString("stretch_state", "Stretch State JSON", "", "Optional full 6-channel StretchingDialog JSON state."),
            P::makeInt("threads", "Threads", -1, true, -1, true, 128, "OpenMP thread count (-1 = default).")
        });
    }

    if (canon == "ColorCalibration") {
        return ParameterSchema("ColorCalibration", "Calibrates RGB color balance via Automatic, Photometric (PCC), Spectrophotometric (SPCC), or Manual factors.", {
            P::makeWorkspaceRef("target", "Target Image", false, "Target RGB image name (alias: input_name)."),
            P::makeWorkspaceRef("input_name", "Input Image", false, "Input RGB image name."),
            P::makeWorkspaceRef("output_name", "Output Image", false, "Output RGB image name (defaults to in-place)."),
            P::makeEnum("mode", "Calibration Mode", "automatic", {"automatic", "auto", "photometric", "pcc", "spectral", "spcc", "manual"}, "Color calibration algorithm."),
            P::makeBool("preserve_bg", "Preserve Background", true, "Keep average sky background level after neutralization."),
            P::makeDouble("min_snr", "Min Star SNR", 5.0, true, 1.0, true, 1000.0, "Minimum star SNR for automatic calibration."),
            P::makeInt("max_stars", "Max Stars", 500, true, 5, true, 10000, "Maximum stars used for automatic calibration."),
            P::makeEnum("catalog", "Catalog", "gaia_dr3", {"gaia_dr3", "apass", "nomad"}, "Reference photometric/spectral catalog."),
            P::makeString("catalog_path", "Catalog Path", "", "Optional local catalog directory override."),
            P::makeDouble("match_radius", "Match Radius (arcsec)", 5.0, true, 0.5, true, 60.0, "Star-to-catalog matching radius in arcseconds."),
            P::makeInt("max_catalog_stars", "Max Catalog Stars", 2000, true, 10, true, 50000, "Maximum catalog stars queried."),
            P::makeInt("max_img_stars", "Max Image Stars", 2000, true, 10, true, 50000, "Maximum image stars matched."),
            P::makeDouble("min_mag", "Min Magnitude", 8.0, true, -2.0, true, 25.0, "Brightest catalog star magnitude."),
            P::makeDouble("max_mag", "Max Magnitude", 16.0, true, 0.0, true, 25.0, "Faintest catalog star magnitude."),
            P::makeEnum("spcc_mode", "SPCC Mode", "auto", {"auto", "osc", "mono"}, "SPCC sensor/filter mode."),
            P::makeString("sensor_profile", "Sensor Profile", "", "SPCC camera QE profile ID."),
            P::makeString("filter_profile", "Filter Profile", "", "SPCC filter profile ID."),
            P::makeString("osc_lpf_profile", "OSC LPF Profile", "", "SPCC OSC UV/IR or dual-band filter ID."),
            P::makeString("mono_r_filter", "Mono R Filter", "", "SPCC mono red filter ID."),
            P::makeString("mono_g_filter", "Mono G Filter", "", "SPCC mono green filter ID."),
            P::makeString("mono_b_filter", "Mono B Filter", "", "SPCC mono blue filter ID."),
            P::makeString("white_ref_profile", "White Reference", "avg_spiral", "SPCC white reference spectrum ID."),
            P::makeString("spcc_db_folder", "SPCC DB Folder", "", "Optional Siril SPCC database path."),
            P::makeDouble("r_shift", "Red Background Shift", 0.0, false, 0.0, false, 0.0, "Manual red channel background offset."),
            P::makeDouble("g_shift", "Green Background Shift", 0.0, false, 0.0, false, 0.0, "Manual green channel background offset."),
            P::makeDouble("b_shift", "Blue Background Shift", 0.0, false, 0.0, false, 0.0, "Manual blue channel background offset."),
            P::makeDouble("r_scale", "Red Scale", 1.0, true, 0.01, true, 100.0, "Manual red channel gain."),
            P::makeDouble("g_scale", "Green Scale", 1.0, true, 0.01, true, 100.0, "Manual green channel gain."),
            P::makeDouble("b_scale", "Blue Scale", 1.0, true, 0.01, true, 100.0, "Manual blue channel gain.")
        });
    }

    if (canon == "Platesolve") {
        return ParameterSchema("Platesolve", "Computes astrometric WCS solution via ASTAP or astrometry.net solve-field.", {
            P::makeWorkspaceRef("input_name", "Input", true, "Input image name."),
            P::makeEnum("solver", "Solver Backend", "astap", {"astap", "astrometry"}, "External plate-solving backend."),
            P::makeDouble("ra_hint", "RA Hint (deg)", -1.0, true, -1.0, true, 360.0, "Right Ascension search center (-1 = from FITS header)."),
            P::makeDouble("dec_hint", "Dec Hint (deg)", -99.0, true, -99.0, true, 90.0, "Declination search center (-99 = from FITS header)."),
            P::makeDouble("focal_length", "Focal Length (mm)", 0.0, true, 0.0, true, 50000.0, "Telescope focal length in mm (0 = from FITS header)."),
            P::makeDouble("pixel_size", "Pixel Size (um)", 0.0, true, 0.0, true, 100.0, "Camera pixel pitch in microns (0 = from FITS header).")
        });
    }

    if (canon == "PixelMath") {
        return ParameterSchema("PixelMath", "Evaluates per-pixel mathematical expressions across workspace images.", {
            P::makeWorkspaceRef("output_name", "Output", false, "Output image name."),
            P::makeEnum("color_space", "Color Space", "RGB", {"RGB", "Grayscale"}, "Output color space."),
            P::makeString("expr_r", "Red Expression", "", "Expression for Red channel."),
            P::makeString("expr_g", "Green Expression", "", "Expression for Green channel."),
            P::makeString("expr_b", "Blue Expression", "", "Expression for Blue channel."),
            P::makeString("expr_k", "Gray Expression", "", "Expression for Grayscale channel."),
            P::makeInt("width", "Fallback Width", 800, true, 1, true, 65536, "Output width when no image variables are referenced."),
            P::makeInt("height", "Fallback Height", 600, true, 1, true, 65536, "Output height when no image variables are referenced."),
            P::makeInt("threads", "Threads", -1, true, -1, true, 128, "OpenMP thread count (-1 = default).")
        });
    }

    if (canon == "RcAstro") {
        return ParameterSchema("RcAstro", "Executes a schema-driven CLI plugin tool (RC-Astro or third-party CLI plugin).", {
            P::makeWorkspaceRef("input_name", "Input", true, "Input Grayscale or RGB image name."),
            P::makeWorkspaceRef("output_name", "Output", false, "Output image name (defaults to in-place)."),
            P::makeString("plugin_binary", "Plugin Binary", "", "Optional CLI plugin executable path (empty = default rc-astro)."),
            P::makeString("product", "Product Key", "", "CLI plugin tool subcommand (e.g. bxt, sxt, nxt)."),
            P::makeString("product_name", "Product Name", "", "Optional human-readable CLI plugin product display name."),
            P::makeString("device", "Compute Device", "auto", "Compute device designator (auto, gpu, gpuN, cpu)."),
            P::makeString("ml_version", "ML Version", "", "Optional ML model version override (empty = latest)."),
            P::makeString("mode", "Preset Mode", "", "Optional mutually-exclusive product mode name.")
        });
    }

    if (canon == "StarNet") {
        return ParameterSchema("StarNet", "Removes stars using external StarNet2 (or legacy StarNet++) CLI.", {
            P::makeWorkspaceRef("input_name", "Input", true, "Input Grayscale or RGB image name."),
            P::makeWorkspaceRef("output_name", "Output", false, "Output starless image name (defaults to in-place)."),
            P::makeBool("linear", "Linear Data", true, "Apply reversible MTF pre-stretch for linear images."),
            P::makeInt("stride", "Tile Stride", 256, true, 2, true, 512, "Even tile stride (2..512)."),
            P::makeBool("upsample", "2x Upsampling", false, "Intermediate 2x upsampling (StarNet2 only)."),
            P::makeBool("generate_stars", "Generate Star Layer", false, "Register extracted star layer as <output>_stars."),
            P::makeBool("generate_mask", "Generate Star Mask", false, "Register star mask as <output>_mask (StarNet2 only)."),
            P::makeBool("disable_highlights_protection", "Disable Highlights Protection", false, "Disable StarNet2 highlight protection."),
            P::makeDouble("shadows_clipping", "Shadows Clipping", -2.8, true, -5.0, true, -0.5, "Linear MTF shadows clipping in MAD units."),
            P::makeDouble("target_background", "Target Background", 0.25, true, 0.05, true, 0.50, "Linear MTF target background median.")
        });
    }

    if (canon == "GraXpert") {
        return ParameterSchema("GraXpert", "Runs GraXpert AI background extraction, denoising, or deconvolution via CLI.", {
            P::makeWorkspaceRef("input_name", "Input", true, "Input Grayscale or RGB image name."),
            P::makeWorkspaceRef("output_name", "Output", false, "Output image name (defaults to in-place)."),
            P::makeEnum("operation", "Operation", "background-extraction",
                        {"background-extraction", "denoising", "deconv-obj", "deconv-stellar"},
                        "GraXpert AI operation."),
            P::makeDouble("smoothing", "Smoothing", 0.0, true, 0.0, true, 1.0, "Background model smoothing (0..1)."),
            P::makeEnum("correction", "Correction Mode", "Subtraction", {"Subtraction", "Division"}, "Background correction mode."),
            P::makeBool("save_background", "Save Background Model", false, "Register background model as <output>_bg."),
            P::makeDouble("strength", "Strength", 0.5, true, 0.0, true, 1.0, "Denoising/deconvolution strength (0..1)."),
            P::makeDouble("psfsize", "PSF Size", 2.0, true, 0.5, true, 10.0, "Deconvolution PSF size in pixels."),
            P::makeInt("batch_size", "Batch Size", 4, true, 1, true, 32, "Inference batch size."),
            P::makeBool("use_gpu", "Use GPU", true, "Enable hardware GPU acceleration.")
        });
    }

    if (canon == "SCNR") {
        return ParameterSchema("SCNR", "Subtractive Chromatic Noise Reduction for green/red/blue color cast removal.", {
            P::makeWorkspaceRef("input_name", "Input Image", false, "Input RGB image name."),
            P::makeWorkspaceRef("output_name", "Output Image", false, "Output RGB image name (defaults to in-place)."),
            P::makeEnum("color", "Color to Remove", "green", {"green", "red", "blue"}, "Target color channel to suppress."),
            P::makeEnum("protection", "Protection Method", "average_neutral",
                        {"average_neutral", "maximum_neutral", "minimum_neutral", "maximum_mask", "additive_mask"},
                        "Chromatic protection method."),
            P::makeDouble("amount", "Amount", 1.0, true, 0.0, true, 1.0, "Suppression strength (0..1)."),
            P::makeBool("preserve_lightness", "Preserve Lightness", true, "Preserve original Rec.709 luminance."),
            P::makeInt("threads", "Threads", -1, true, -1, true, 128, "OpenMP thread count (-1 = default).")
        });
    }

    if (canon == "ChannelOperations") {
        return ParameterSchema("ChannelOperations", "Splits RGB/CFA images into channels, combines LRGB, or mixes narrowband palettes (SHO/HOO/Foraxx/Custom).", {
            P::makeEnum("mode", "Mode", "split_rgb", {"split_rgb", "split_cfa", "combine_lrgb", "palette_mix"}, "Channel operation mode."),
            P::makeWorkspaceRef("input_name", "Input Image", false, "Input image for split_rgb or split_cfa."),
            P::makeWorkspaceRef("output_name", "Output Name/Prefix", false, "Output image name or split prefix."),
            P::makeEnum("bayer_pattern", "Bayer Pattern", "RGGB", {"RGGB", "BGGR", "GRBG", "GBRG"}, "CFA Bayer pattern for split_cfa."),
            P::makeBool("extract_luminance", "Extract Luminance", false, "Also extract Rec.709 luminance channel in split_rgb."),
            P::makeWorkspaceRef("r_name", "Red Channel", false, "Red grayscale image for combine_lrgb."),
            P::makeWorkspaceRef("g_name", "Green Channel", false, "Green grayscale image for combine_lrgb."),
            P::makeWorkspaceRef("b_name", "Blue Channel", false, "Blue grayscale image for combine_lrgb."),
            P::makeWorkspaceRef("l_name", "Luminance Channel", false, "Optional Luminance grayscale image."),
            P::makeDouble("w_r", "Red Weight", 1.0, true, 0.0, true, 5.0, "Red channel multiplier."),
            P::makeDouble("w_g", "Green Weight", 1.0, true, 0.0, true, 5.0, "Green channel multiplier."),
            P::makeDouble("w_b", "Blue Weight", 1.0, true, 0.0, true, 5.0, "Blue channel multiplier."),
            P::makeDouble("l_weight", "Luminance Weight", 1.0, true, 0.0, true, 1.0, "Luminance blend factor."),
            P::makeDouble("saturation", "Saturation", 1.0, true, 0.0, true, 3.0, "Color saturation multiplier."),
            P::makeBool("linear_fit", "Linear Fit", false, "Match channel medians and dispersions before combining."),
            P::makeEnum("linear_fit_ref", "Linear Fit Reference", "G", {"R", "G", "B", "L"}, "Reference channel for Linear Fit."),
            P::makeEnum("palette", "Narrowband Palette", "sho", {"sho", "hoo", "foraxx", "hos", "ohs", "custom"}, "Narrowband mixing palette."),
            P::makeWorkspaceRef("sii_name", "SII Channel", false, "SII grayscale image for palette_mix."),
            P::makeWorkspaceRef("ha_name", "Ha Channel", false, "Ha grayscale image for palette_mix."),
            P::makeWorkspaceRef("oiii_name", "OIII Channel", false, "OIII grayscale image for palette_mix."),
            P::makeDouble("r_sii", "R <- SII", 1.0, true, 0.0, true, 2.0, "Custom matrix R from SII."),
            P::makeDouble("r_ha", "R <- Ha", 0.0, true, 0.0, true, 2.0, "Custom matrix R from Ha."),
            P::makeDouble("r_oiii", "R <- OIII", 0.0, true, 0.0, true, 2.0, "Custom matrix R from OIII."),
            P::makeDouble("g_sii", "G <- SII", 0.0, true, 0.0, true, 2.0, "Custom matrix G from SII."),
            P::makeDouble("g_ha", "G <- Ha", 1.0, true, 0.0, true, 2.0, "Custom matrix G from Ha."),
            P::makeDouble("g_oiii", "G <- OIII", 0.0, true, 0.0, true, 2.0, "Custom matrix G from OIII."),
            P::makeDouble("b_sii", "B <- SII", 0.0, true, 0.0, true, 2.0, "Custom matrix B from SII."),
            P::makeDouble("b_ha", "B <- Ha", 0.0, true, 0.0, true, 2.0, "Custom matrix B from Ha."),
            P::makeDouble("b_oiii", "B <- OIII", 1.0, true, 0.0, true, 2.0, "Custom matrix B from OIII."),
            P::makeInt("threads", "Threads", -1, true, -1, true, 128, "OpenMP thread count (-1 = default).")
        });
    }

    if (canon == "RangeMask") {
        return ParameterSchema("RangeMask", "Generates a grayscale range mask from image luminance, lightness, saturation, chroma, hue, channel, or local gradient.", {
            P::makeWorkspaceRef("input_name", "Input Image", true, "Source Grayscale or RGB image."),
            P::makeWorkspaceRef("output_name", "Output Mask", false, "Output grayscale mask name (default: <input>_mask)."),
            P::makeEnum("quantity", "Quantity", "luminance",
                        {"luminance", "lightness", "saturation", "chroma", "hue", "red", "green", "blue", "gradient"},
                        "Image quantity used for range selection."),
            P::makeDouble("lower_limit", "Lower Limit", 0.0, true, 0.0, true, 1.0, "Lower range bound [0..1]."),
            P::makeDouble("upper_limit", "Upper Limit", 1.0, true, 0.0, true, 1.0, "Upper range bound [0..1]."),
            P::makeDouble("fuzziness", "Fuzziness", 0.0, true, 0.0, true, 1.0, "Soft transition roll-off width [0..1]."),
            P::makeDouble("smoothness", "Smoothness (Sigma)", 0.0, true, 0.0, true, 50.0, "Gaussian blur sigma in pixels."),
            P::makeBool("screening", "Screening", false, "Multiply mask by the selected quantity value."),
            P::makeBool("invert", "Invert Mask", false, "Invert the generated mask (1 - mask)."),
            P::makeBool("apply_as_mask", "Apply as Mask", false, "Attach generated mask to the source image."),
            P::makeInt("threads", "Threads", -1, true, -1, true, 128, "OpenMP thread count (-1 = default).")
        });
    }

    if (canon == "FrameAlignment") {
        return ParameterSchema("FrameAlignment", "Transforms a target image into the coordinate space and dimensions of a reference image using WCS reprojection or constellation matching.", {
            P::makeWorkspaceRef("reference_name", "Reference Image", true, "Reference Grayscale or RGB image defining the output space."),
            P::makeWorkspaceRef("input_name", "Target Image", true, "Moving Grayscale or RGB image to transform into the reference space."),
            P::makeWorkspaceRef("output_name", "Output Image", false, "Output aligned image name (default: <input>_aligned)."),
            P::makeEnum("method", "Alignment Method", "auto", {"auto", "wcs", "constellation"},
                        "Auto uses WCS reprojection if both images are plate-solved, otherwise Constellation Matching."),
            P::makeEnum("interpolation", "Interpolation", "lanczos3", {"lanczos3", "lanczos4", "bicubic", "bilinear"},
                        "Resampling kernel used to warp the target image."),
            P::makeEnum("fill_mode", "Out-of-Bounds Fill", "zero", {"zero", "nan"},
                        "Value assigned to output pixels outside the target image overlap."),
            P::makeEnum("transformation_model", "Transformation Model", "affine", {"affine", "rigid"},
                        "Geometric model fitted in Constellation Matching mode."),
            P::makeBool("allow_scale_change", "Allow Scale Change", true,
                        "Allow matching across different pixel scales, focal lengths, or mirror flips (Affine mode)."),
            P::makeDouble("snr_min", "Min Star SNR", 5.0, true, 1.0, true, 100.0,
                          "Minimum star signal-to-noise ratio for constellation matching."),
            P::makeInt("max_stars", "Max Stars", 250, true, 10, true, 2000,
                       "Maximum brightest stars used for constellation matching."),
            P::makeDouble("match_tolerance", "Match Tolerance (px)", 2.0, true, 0.2, true, 20.0,
                          "Maximum star matching residual in pixels."),
            P::makeInt("threads", "Threads", -1, true, -1, true, 128, "OpenMP thread count (-1 = default).")
        });
    }

    return ParameterSchema(canon, "", {});
}

std::vector<ParameterSchema> Algorithm::allSchemas() {
    std::vector<ParameterSchema> schemas;
    for (const auto& n : registeredNames()) {
        schemas.push_back(schemaForName(n));
    }
    return schemas;
}

} // namespace blastro
