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

#include "core/ImageBatch.h"
#include "core/MathUtils.h"
#include <cmath>
#include <stdexcept>

namespace blastro {

ImageBatch::ImageBatch(int count, LoaderFunc loader, const std::vector<std::string>& names, const std::vector<std::string>& filepaths)
    : m_count(count), m_cache(count), m_names(names), m_filepaths(filepaths), m_selected(count, true), m_metadata(count) {
    if (count <= 0) {
        throw std::invalid_argument("Batch must contain at least one image");
    }
    if (!loader) {
        throw std::invalid_argument("Batch loader function cannot be null");
    }

    m_loaders.resize(count);
    for (int i = 0; i < count; ++i) {
        m_loaders[i] = [loader, i]() { return loader(i); };
    }
    
    // Ensure m_names is populated with fallback values if empty or partially empty
    if (m_names.size() < static_cast<size_t>(count)) {
        m_names.resize(count);
    }
    for (int i = 0; i < count; ++i) {
        if (m_names[i].empty()) {
            m_names[i] = "Frame " + std::to_string(i + 1);
        }
    }

    // Ensure m_filepaths is populated
    if (m_filepaths.size() < static_cast<size_t>(count)) {
        m_filepaths.resize(count);
    }
}

int ImageBatch::count() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_count;
}

ImageVariant ImageBatch::getImage(int index) {
    if (index < 0 || index >= m_count) {
        throw std::out_of_range("Batch index out of range");
    }
    
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        const auto& cached = m_cache[index];
        bool isCached = true;
        if (std::holds_alternative<GrayscaleImagePtr>(cached) && std::get<GrayscaleImagePtr>(cached) == nullptr) {
            isCached = false;
        } else if (std::holds_alternative<RGBImagePtr>(cached) && std::get<RGBImagePtr>(cached) == nullptr) {
            isCached = false;
        } else if (cached.index() == 0 && !std::get<0>(cached)) {
            isCached = false;
        }
        if (isCached) {
            return cached;
        }
    }
    
    // Load without holding the lock so multiple threads can load different images simultaneously
    ImageVariant loaded = m_loaders[index]();
    
    std::lock_guard<std::mutex> lock(m_mutex);
    m_cache[index] = loaded;
    return loaded;
}

std::string ImageBatch::frameName(int index) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (index < 0 || index >= m_count) {
        throw std::out_of_range("Batch index out of range");
    }
    return m_names[index];
}

bool ImageBatch::frameMetricValueUnlocked(int index, const std::string& metric, double& outVal) const {
    const FrameMetadata& meta = m_metadata[index];
    if (metric == "starCount") {
        outVal = static_cast<double>(meta.starCount);
        return true;
    }
    if (metric == "fwhm") {
        outVal = meta.fwhm;
        return true;
    }
    if (metric == "snr") {
        outVal = meta.snr;
        return true;
    }
    if (metric == "skyBackground") {
        outVal = meta.skyBackground;
        return true;
    }
    if (metric == "dx") {
        if (!meta.registered) return false;
        if (meta.sourceWidth > 0 && meta.sourceHeight > 0) {
            outVal = MathUtils::centerShift(meta.transform, meta.sourceWidth, meta.sourceHeight).first;
        } else {
            outVal = meta.dx;
        }
        return true;
    }
    if (metric == "dy") {
        if (!meta.registered) return false;
        if (meta.sourceWidth > 0 && meta.sourceHeight > 0) {
            outVal = MathUtils::centerShift(meta.transform, meta.sourceWidth, meta.sourceHeight).second;
        } else {
            outVal = meta.dy;
        }
        return true;
    }
    if (metric == "theta") {
        if (!meta.registered) return false;
        outVal = meta.theta * 180.0 / M_PI;
        return true;
    }
    return false;
}

bool ImageBatch::framePassesMetricFilterUnlocked(int index, const std::string& metric) const {
    auto it = m_metricFilters.find(metric);
    if (it == m_metricFilters.end()) {
        return true;
    }
    double val = 0.0;
    if (!frameMetricValueUnlocked(index, metric, val)) {
        return false;
    }
    const double eps = 1e-9;
    return val >= it->second.first - eps && val <= it->second.second + eps;
}

bool ImageBatch::isFrameSelectedUnlocked(int index) const {
    if (!m_selected[index]) {
        return false;
    }
    for (const auto& pair : m_metricFilters) {
        if (!framePassesMetricFilterUnlocked(index, pair.first)) {
            return false;
        }
    }
    return true;
}

bool ImageBatch::isFrameSelected(int index) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (index < 0 || index >= m_count) {
        throw std::out_of_range("Batch index out of range");
    }
    return isFrameSelectedUnlocked(index);
}

void ImageBatch::setFrameSelected(int index, bool selected) {
    setFrameManuallySelected(index, selected);
}

bool ImageBatch::isFrameManuallySelected(int index) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (index < 0 || index >= m_count) {
        throw std::out_of_range("Batch index out of range");
    }
    return m_selected[index];
}

void ImageBatch::setFrameManuallySelected(int index, bool selected) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (index < 0 || index >= m_count) {
        throw std::out_of_range("Batch index out of range");
    }
    m_selected[index] = selected;
}

void ImageBatch::setMetricFilter(const std::string& metric, double minVal, double maxVal) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (minVal > maxVal) {
        std::swap(minVal, maxVal);
    }
    m_metricFilters[metric] = {minVal, maxVal};
}

void ImageBatch::clearMetricFilter(const std::string& metric) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_metricFilters.erase(metric);
}

void ImageBatch::clearAllMetricFilters() {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_metricFilters.clear();
}

bool ImageBatch::hasMetricFilter(const std::string& metric) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_metricFilters.find(metric) != m_metricFilters.end();
}

std::pair<double, double> ImageBatch::metricFilter(const std::string& metric) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_metricFilters.find(metric);
    if (it != m_metricFilters.end()) {
        return it->second;
    }
    return {0.0, 0.0};
}

std::map<std::string, std::pair<double, double>> ImageBatch::metricFilters() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_metricFilters;
}

bool ImageBatch::frameMetricValue(int index, const std::string& metric, double& outVal) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (index < 0 || index >= m_count) {
        throw std::out_of_range("Batch index out of range");
    }
    return frameMetricValueUnlocked(index, metric, outVal);
}

bool ImageBatch::framePassesMetricFilter(int index, const std::string& metric) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (index < 0 || index >= m_count) {
        throw std::out_of_range("Batch index out of range");
    }
    return framePassesMetricFilterUnlocked(index, metric);
}

FrameFilterStatus ImageBatch::frameFilterStatus(int index, const std::string& metric) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (index < 0 || index >= m_count) {
        throw std::out_of_range("Batch index out of range");
    }
    if (!framePassesMetricFilterUnlocked(index, metric)) {
        return FrameFilterStatus::ExcludedByMetric;
    }
    if (!m_selected[index]) {
        return FrameFilterStatus::ExcludedByOther;
    }
    for (const auto& pair : m_metricFilters) {
        if (pair.first == metric) continue;
        if (!framePassesMetricFilterUnlocked(index, pair.first)) {
            return FrameFilterStatus::ExcludedByOther;
        }
    }
    return FrameFilterStatus::Included;
}

std::string ImageBatch::frameFilepath(int index) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (index < 0 || index >= m_count) {
        throw std::out_of_range("Batch index out of range");
    }
    return m_filepaths[index];
}

void ImageBatch::setFrameFilepath(int index, const std::string& path) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (index < 0 || index >= m_count) {
        throw std::out_of_range("Batch index out of range");
    }
    m_filepaths[index] = path;
}

void ImageBatch::setFrameLoader(int index, FrameLoader loader) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (index < 0 || index >= m_count) {
        throw std::out_of_range("Batch index out of range");
    }
    m_loaders[index] = loader;
}

void ImageBatch::addFrame(const std::string& name, const std::string& filepath, FrameLoader loader) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_count++;
    m_names.push_back(name);
    m_filepaths.push_back(filepath);
    m_selected.push_back(true);
    m_cache.push_back(ImageVariant());
    m_loaders.push_back(loader);
    m_metadata.push_back(FrameMetadata());
}

void ImageBatch::clearCache(int index) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (index < 0 || index >= m_count) {
        throw std::out_of_range("Batch index out of range");
    }
    m_cache[index] = ImageVariant();
}

void ImageBatch::clearCache() {
    std::lock_guard<std::mutex> lock(m_mutex);
    for (int i = 0; i < m_count; ++i) {
        m_cache[i] = ImageVariant();
    }
}

FrameMetadata ImageBatch::frameMetadata(int index) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (index < 0 || index >= m_count) {
        throw std::out_of_range("Batch index out of range");
    }
    return m_metadata[index];
}

void ImageBatch::setFrameMetadata(int index, const FrameMetadata& metadata) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (index < 0 || index >= m_count) {
        throw std::out_of_range("Batch index out of range");
    }
    m_metadata[index] = metadata;
}

std::vector<std::pair<double, double>> ImageBatch::bgeControlPoints() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_bgeControlPoints;
}

void ImageBatch::setBgeControlPoints(const std::vector<std::pair<double, double>>& pts, int refFrameIndex) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_bgeControlPoints = pts;
    if (pts.empty()) {
        m_bgeRefFrameIndex = -1;
    } else if (refFrameIndex >= 0 && refFrameIndex < m_count) {
        m_bgeRefFrameIndex = refFrameIndex;
    }
}

int ImageBatch::bgeRefFrameIndex() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_bgeRefFrameIndex;
}

bool ImageBatch::shareBgeControlPoints() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_shareBgeControlPoints;
}

void ImageBatch::setShareBgeControlPoints(bool share) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_shareBgeControlPoints = share;
}

std::vector<std::pair<double, double>> ImageBatch::bgeControlPointsForFrame(int frameIndex) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_shareBgeControlPoints || m_bgeControlPoints.empty()) {
        return {};
    }
    if (frameIndex < 0 || frameIndex >= m_count) {
        return m_bgeControlPoints;
    }
    if (m_bgeRefFrameIndex >= 0 && m_bgeRefFrameIndex < m_count && frameIndex != m_bgeRefFrameIndex) {
        const auto& refMeta = m_metadata[m_bgeRefFrameIndex];
        const auto& targetMeta = m_metadata[frameIndex];
        if (refMeta.registered && targetMeta.registered) {
            auto invTrans = MathUtils::invertAffine(targetMeta.transform);
            auto tRefToTarget = MathUtils::multiplyAffine(invTrans, refMeta.transform);
            std::vector<std::pair<double, double>> projected;
            projected.reserve(m_bgeControlPoints.size());
            for (const auto& pt : m_bgeControlPoints) {
                projected.push_back(MathUtils::transformPoint(tRefToTarget, pt.first, pt.second));
            }
            return projected;
        }
    }
    return m_bgeControlPoints;
}

} // namespace blastro
