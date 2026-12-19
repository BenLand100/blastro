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
#include "GrayscaleImage.h"
#include "RGBImage.h"
#include "Star.h"
#include "ImageMetadata.h"
#include <vector>
#include <variant>
#include <functional>
#include <memory>
#include <mutex>
#include <array>
#include <map>
#include <string>

namespace blastro {

enum class FrameFilterStatus {
    Included,          // Passes manual checkbox AND all active metric filters
    ExcludedByMetric,  // Fails the currently plotted metric's active filter
    ExcludedByOther    // Passes the currently plotted metric, but fails manual checkbox or another metric's filter
};

using ImageVariant = std::variant<GrayscaleImagePtr, RGBImagePtr>;

struct FrameMetadata {
    bool registered = false;
    double dx = 0.0;
    double dy = 0.0;
    double theta = 0.0;
    std::array<double, 6> transform = {1.0, 0.0, 0.0, 0.0, 1.0, 0.0}; // [a, b, tx, c, d, ty]
    int starCount = 0;
    double fwhm = 0.0;
    double snr = 0.0;
    double skyBackground = 0.0; // Estimated sky background median (linear [0,1])
    std::string dateObs;        // Capture timestamp from FITS DATE-OBS
    std::vector<Star> stars; // Stored registered stars (in-memory only)
    int sourceWidth = 0;  // Original un-upscaled frame width (preserved across alignment/drizzle)
    int sourceHeight = 0; // Original un-upscaled frame height (preserved across alignment/drizzle)
    ImageMetadata baseMetadata;
};

class ImageBatch {
public:
    using LoaderFunc = std::function<ImageVariant(int)>;
    using FrameLoader = std::function<ImageVariant()>;

    ImageBatch(int count, LoaderFunc loader, const std::vector<std::string>& names = {}, const std::vector<std::string>& filepaths = {});
    ~ImageBatch() = default;
    
    int count() const;
    ImageVariant getImage(int index);

    std::string frameName(int index) const;
    // Dynamic inclusion: logical AND of manual checkbox and all active metric filters
    bool isFrameSelected(int index) const;
    // Sets the manual checkbox state (alias for setFrameManuallySelected)
    void setFrameSelected(int index, bool selected);

    bool isFrameManuallySelected(int index) const;
    void setFrameManuallySelected(int index, bool selected);

    // Metric filter ranges (logical AND criteria)
    void setMetricFilter(const std::string& metric, double minVal, double maxVal);
    void clearMetricFilter(const std::string& metric);
    void clearAllMetricFilters();
    bool hasMetricFilter(const std::string& metric) const;
    std::pair<double, double> metricFilter(const std::string& metric) const;
    std::map<std::string, std::pair<double, double>> metricFilters() const;

    bool frameMetricValue(int index, const std::string& metric, double& outVal) const;
    bool framePassesMetricFilter(int index, const std::string& metric) const;
    FrameFilterStatus frameFilterStatus(int index, const std::string& metric) const;

    std::string frameFilepath(int index) const;
    void setFrameFilepath(int index, const std::string& path);
    void setFrameLoader(int index, FrameLoader loader);
    void addFrame(const std::string& name, const std::string& filepath, FrameLoader loader);

    // Memory management: clear cached frames from RAM
    void clearCache(int index);
    void clearCache();

    FrameMetadata frameMetadata(int index) const;
    void setFrameMetadata(int index, const FrameMetadata& metadata);

    // Shared Background Gradient Extraction (BGE) control points across the batch
    std::vector<std::pair<double, double>> bgeControlPoints() const;
    void setBgeControlPoints(const std::vector<std::pair<double, double>>& pts, int refFrameIndex = -1);
    int bgeRefFrameIndex() const;
    bool shareBgeControlPoints() const;
    void setShareBgeControlPoints(bool share);
    // Returns shared control points projected into frameIndex's coordinates (if registered),
    // or empty if sharing is disabled or no shared points are set.
    std::vector<std::pair<double, double>> bgeControlPointsForFrame(int frameIndex) const;

private:
    bool frameMetricValueUnlocked(int index, const std::string& metric, double& outVal) const;
    bool framePassesMetricFilterUnlocked(int index, const std::string& metric) const;
    bool isFrameSelectedUnlocked(int index) const;

    int m_count;
    std::vector<FrameLoader> m_loaders;
    std::vector<ImageVariant> m_cache;
    std::vector<std::string> m_names;
    std::vector<std::string> m_filepaths;
    std::vector<bool> m_selected;
    std::map<std::string, std::pair<double, double>> m_metricFilters;
    std::vector<FrameMetadata> m_metadata;
    std::vector<std::pair<double, double>> m_bgeControlPoints;
    int m_bgeRefFrameIndex = -1;
    bool m_shareBgeControlPoints = true;
    mutable std::mutex m_mutex;
};

using ImageBatchPtr = std::shared_ptr<ImageBatch>;

} // namespace blastro

