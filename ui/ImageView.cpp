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

#include "ImageView.h"
#include "core/Preferences.h"
#include "core/MaskUtils.h"
#include "algorithms/StretchingAlgorithm.h"
#include "algorithms/Warping.h"
#include <QScrollBar>
#include <QMouseEvent>
#include <QKeyEvent>
#include <QJsonObject>
#include <QJsonArray>
#include <QTimer>
#include <cmath>
#include <algorithm>
#include <limits>
#include <vector>

namespace blastro {

namespace {

inline void fillBayerMap(const std::string& pattern, int bayerMap[2][2]) {
    // 0 = R, 1 = G, 2 = B
    if (pattern == "BGGR") {
        bayerMap[0][0] = 2; bayerMap[0][1] = 1;
        bayerMap[1][0] = 1; bayerMap[1][1] = 0;
    } else if (pattern == "GBRG") {
        bayerMap[0][0] = 1; bayerMap[0][1] = 2;
        bayerMap[1][0] = 0; bayerMap[1][1] = 1;
    } else if (pattern == "GRBG") {
        bayerMap[0][0] = 1; bayerMap[0][1] = 0;
        bayerMap[1][0] = 2; bayerMap[1][1] = 1;
    } else { // RGGB
        bayerMap[0][0] = 0; bayerMap[0][1] = 1;
        bayerMap[1][0] = 1; bayerMap[1][1] = 2;
    }
}

inline void sampleBilinearCFA(const float* buf, int w, int h, int x, int y,
                              const int bayerMap[2][2], float& r, float& g, float& b) {
    const int xm = (x > 0) ? (x - 1) : 0;
    const int xp = (x + 1 < w) ? (x + 1) : (w - 1);
    const int ym = (y > 0) ? (y - 1) : 0;
    const int yp = (y + 1 < h) ? (y + 1) : (h - 1);

    const int rowY  = y * w;
    const int rowYm = ym * w;
    const int rowYp = yp * w;

    const int c = bayerMap[y & 1][x & 1];
    if (c == 0) {
        r = buf[rowY + x];
        g = 0.25f * (buf[rowYm + x] + buf[rowYp + x] + buf[rowY + xm] + buf[rowY + xp]);
        b = 0.25f * (buf[rowYm + xm] + buf[rowYm + xp] + buf[rowYp + xm] + buf[rowYp + xp]);
    } else if (c == 2) {
        b = buf[rowY + x];
        g = 0.25f * (buf[rowYm + x] + buf[rowYp + x] + buf[rowY + xm] + buf[rowY + xp]);
        r = 0.25f * (buf[rowYm + xm] + buf[rowYm + xp] + buf[rowYp + xm] + buf[rowYp + xp]);
    } else {
        g = buf[rowY + x];
        const float hAvg = 0.5f * (buf[rowY + xm] + buf[rowY + xp]);
        const float vAvg = 0.5f * (buf[rowYm + x] + buf[rowYp + x]);
        if (bayerMap[y & 1][(x ^ 1) & 1] == 0) {
            r = hAvg;
            b = vAvg;
        } else {
            b = hAvg;
            r = vAvg;
        }
    }
}

inline bool isValidBayerKeyword(const std::string& raw) {
    std::string cleaned;
    cleaned.reserve(raw.size());
    for (char ch : raw) {
        if (!std::isspace(static_cast<unsigned char>(ch)) && ch != '\'' && ch != '"') {
            cleaned.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(ch))));
        }
    }
    return cleaned == "RGGB" || cleaned == "BGGR" || cleaned == "GBRG" || cleaned == "GRBG";
}

} // namespace

ImageView::ImageView(QWidget* parent)
    : QGraphicsView(parent),
      m_scene(new QGraphicsScene(this)),
      m_zoomFactor(1.0),
      m_displayMode(Normal),
      m_blackpoint({0.0, 0.0, 0.0}),
      m_whitepoint({1.0, 1.0, 1.0}),
      m_midpoint({0.5, 0.5, 0.5}),
      m_isPanning(false),
      m_isFrameSelected(true) {
      
    setScene(m_scene);
    viewport()->setMouseTracking(true);
    
    // Set view properties
    setRenderHint(QPainter::Antialiasing, false); // Keep pixels sharp
    setRenderHint(QPainter::SmoothPixmapTransform, false);
    setTransformationAnchor(QGraphicsView::AnchorUnderMouse);
    setResizeAnchor(QGraphicsView::AnchorUnderMouse);
    
    // UI Styling - Dark theme for astro imaging
    setStyleSheet("background-color: #1e1e1e; border: none;");
    setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);

    // Precompute initial LUT
    updateLUT();
}

void ImageView::setImage(const ImageVariant& image, bool preserveStretch, bool preserveZoom) {
    clearCLAHE();
    m_currentImage = image;
    m_previewImage = ImageVariant();
    m_livePreviewLut.clear();
    m_livePreviewSatLut.clear();
    m_livePreviewLumLut.clear();
    m_hasSelection = false;
    m_selectionRect = QRect();
    emit selectionChanged();
    
    // Set scene rect to the image dimensions
    int w = 0, h = 0;
    if (std::holds_alternative<GrayscaleImagePtr>(m_currentImage)) {
        auto img = std::get<GrayscaleImagePtr>(m_currentImage);
        if (img) { w = img->width(); h = img->height(); }
    } else if (std::holds_alternative<RGBImagePtr>(m_currentImage)) {
        auto img = std::get<RGBImagePtr>(m_currentImage);
        if (img) { w = img->width(); h = img->height(); }
    }
    m_scene->setSceneRect(0, 0, w, h);
    
    // Auto-fit to the MDI window on load, unless preserving zoom
    if (!preserveZoom) {
        if (!fitToWindow()) {
            m_fitOnNextResize = true;
        }
    }
    
    if (preserveStretch) {
        updateView();
    } else {
        if (m_displayMode == Autostretch) {
            runAutostretch();
        } else {
            updateView();
        }
    }
}

void ImageView::setDisplayMode(DisplayMode mode, bool cycle) {
    m_hasShownDisplayMode = true;
    if (mode == Autostretch) {
        if (m_displayMode == Autostretch) {
            if (cycle) {
                m_autoStretchLevel = (m_autoStretchLevel + 1) % 3;
            }
        } else {
            m_autoStretchLevel = 0; // Start with the lowest intensity
        }
        m_displayMode = Autostretch;
        runAutostretch();
    } else if (mode == LocalHist) {
        if (m_displayMode == LocalHist) {
            if (cycle) {
                m_localHistLevel = (m_localHistLevel + 1) % 3;
                clearCLAHE(); // Recompute cache for new clipLimitVal
            }
        } else {
            m_localHistLevel = 0; // Start with lowest intensity
        }
        m_displayMode = LocalHist;
        updateView();
    } else {
        m_displayMode = mode;
        updateLUT(); // Precompute LUT for the new mode
        updateView();
    }
    emit displayModeChanged();
}

void ImageView::setAutoStretchLevel(int level) {
    m_hasShownDisplayMode = true;
    m_autoStretchLevel = std::max(0, std::min(2, level));
    m_displayMode = Autostretch;
    runAutostretch();
    emit displayModeChanged();
}

void ImageView::setLocalHistLevel(int level) {
    m_hasShownDisplayMode = true;
    int newLvl = std::max(0, std::min(2, level));
    if (m_localHistLevel != newLvl || m_displayMode != LocalHist) {
        m_localHistLevel = newLvl;
        clearCLAHE();
        m_displayMode = LocalHist;
        updateView();
        emit displayModeChanged();
    }
}

ImageVariant ImageView::renderLocalHistImage(int level) {
    DisplayMode prevMode = m_displayMode;
    int prevLevel = m_localHistLevel;
    CfaPreviewMode prevCfa = m_cfaPreviewMode;

    m_cfaPreviewMode = CfaOff;
    m_localHistLevel = std::max(0, std::min(2, level));
    clearCLAHE();
    m_displayMode = LocalHist;
    ensureLocalHistComputed();

    ImageVariant actImg = activeImage();
    ImageVariant result = actImg;

    if (std::holds_alternative<GrayscaleImagePtr>(actImg)) {
        auto src = std::get<GrayscaleImagePtr>(actImg);
        if (src && !m_claheGray.empty() && static_cast<int>(m_claheGray.size()) == src->width() * src->height()) {
            auto dst = std::make_shared<GrayscaleImage>(src->width(), src->height());
            dst->setMetadata(src->metadata());
            std::copy(m_claheGray.begin(), m_claheGray.end(), dst->buffer()->data());
            result = dst;
        }
    } else if (std::holds_alternative<RGBImagePtr>(actImg)) {
        auto src = std::get<RGBImagePtr>(actImg);
        int np = src ? (src->width() * src->height()) : 0;
        if (src && static_cast<int>(m_claheR.size()) == np &&
            static_cast<int>(m_claheG.size()) == np &&
            static_cast<int>(m_claheB.size()) == np) {
            auto dst = std::make_shared<RGBImage>(src->width(), src->height());
            dst->setMetadata(src->metadata());
            std::copy(m_claheR.begin(), m_claheR.end(), dst->r()->buffer()->data());
            std::copy(m_claheG.begin(), m_claheG.end(), dst->g()->buffer()->data());
            std::copy(m_claheB.begin(), m_claheB.end(), dst->b()->buffer()->data());
            result = dst;
        }
    }

    m_cfaPreviewMode = prevCfa;
    m_localHistLevel = prevLevel;
    clearCLAHE();
    setDisplayMode(prevMode, false);
    return result;
}

void ImageView::setChannelMode(ChannelMode mode) {
    if (m_channelMode != mode) {
        m_channelMode = mode;
        updateView();
    }
}

bool ImageView::hasBayerMetadata() const {
    ImageVariant actImg = activeImage();
    if (!std::holds_alternative<GrayscaleImagePtr>(actImg)) return false;
    auto img = std::get<GrayscaleImagePtr>(actImg);
    if (!img) return false;
    auto it = img->metadata().fitsKeywords.find("BAYERPAT");
    if (it == img->metadata().fitsKeywords.end()) return false;
    return isValidBayerKeyword(it->second);
}

std::string ImageView::resolvedCfaPattern() const {
    if (!m_cfaPatternOverride.empty()) {
        return Warping::normalizeBayerPattern(m_cfaPatternOverride);
    }
    ImageVariant actImg = activeImage();
    if (std::holds_alternative<GrayscaleImagePtr>(actImg)) {
        auto img = std::get<GrayscaleImagePtr>(actImg);
        if (img) {
            auto it = img->metadata().fitsKeywords.find("BAYERPAT");
            if (it != img->metadata().fitsKeywords.end() && isValidBayerKeyword(it->second)) {
                return Warping::normalizeBayerPattern(it->second);
            }
        }
    }
    return "RGGB";
}

bool ImageView::isCfaPreviewActive() const {
    return m_cfaPreviewMode != CfaOff && std::holds_alternative<GrayscaleImagePtr>(activeImage());
}

void ImageView::setCfaPreviewMode(CfaPreviewMode mode) {
    if (m_cfaPreviewMode == mode) return;
    m_cfaPreviewMode = mode;
    if (m_cfaPreviewMode == CfaOff && std::holds_alternative<GrayscaleImagePtr>(activeImage())) {
        m_channelMode = RGB_ALL;
    }
    clearCLAHE();
    if (m_displayMode == Autostretch) {
        runAutostretch();
    } else {
        updateView();
    }
    emit cfaPreviewChanged(m_cfaPreviewMode, QString::fromStdString(resolvedCfaPattern()));
}

void ImageView::setCfaPatternOverride(const std::string& pattern) {
    std::string normalized = pattern.empty() ? std::string() : Warping::normalizeBayerPattern(pattern);
    if (m_cfaPatternOverride == normalized) return;
    m_cfaPatternOverride = normalized;
    clearCLAHE();
    if (m_displayMode == Autostretch && isCfaPreviewActive()) {
        runAutostretch();
    } else {
        updateView();
    }
    emit cfaPreviewChanged(m_cfaPreviewMode, QString::fromStdString(resolvedCfaPattern()));
}

void ImageView::clearCLAHE() {
    m_claheGray.clear();
    m_claheR.clear();
    m_claheG.clear();
    m_claheB.clear();
}

void ImageView::setUpdatesSuspended(bool suspended) {
    if (m_updatesSuspended != suspended) {
        m_updatesSuspended = suspended;
        if (!m_updatesSuspended) {
            clearCLAHE();
        }
        updateView();
    }
}

static void runFastCLAHE(const float* src, float* dst, int width, int height, int gridX = 8, int gridY = 8, float clipLimitVal = 40.0f) {
    if (width <= 0 || height <= 0 || !src || !dst) return;
    int numBins = 256;
    int tileSizeX = width / gridX;
    int tileSizeY = height / gridY;
    if (tileSizeX <= 0 || tileSizeY <= 0) return;

    // 1. Compute histograms for each tile in parallel
    std::vector<std::vector<int>> histograms(gridX * gridY, std::vector<int>(numBins, 0));
    
    #pragma omp parallel for collapse(2)
    for (int ty = 0; ty < gridY; ++ty) {
        for (int tx = 0; tx < gridX; ++tx) {
            int tileIdx = ty * gridX + tx;
            int xStart = tx * tileSizeX;
            int yStart = ty * tileSizeY;
            int xEnd = (tx == gridX - 1) ? width : xStart + tileSizeX;
            int yEnd = (ty == gridY - 1) ? height : yStart + tileSizeY;
            int tilePixels = (xEnd - xStart) * (yEnd - yStart);

            auto& hist = histograms[tileIdx];
            for (int y = yStart; y < yEnd; ++y) {
                for (int x = xStart; x < xEnd; ++x) {
                    float val = src[y * width + x];
                    if (!std::isfinite(val)) val = 0.0f;
                    int bin = std::max(0, std::min(numBins - 1, static_cast<int>(val * (numBins - 1))));
                    hist[bin]++;
                }
            }

            // Clip histogram
            int clipLimit = static_cast<int>(clipLimitVal * tilePixels / numBins);
            if (clipLimit < 1) clipLimit = 1;
            int excess = 0;
            for (int b = 0; b < numBins; ++b) {
                if (hist[b] > clipLimit) {
                    excess += hist[b] - clipLimit;
                    hist[b] = clipLimit;
                }
            }
            int binIncr = excess / numBins;
            int remainder = excess % numBins;
            for (int b = 0; b < numBins; ++b) {
                hist[b] += binIncr;
            }
            for (int b = 0; b < remainder; ++b) {
                hist[b]++;
            }

            // Convert to CDF
            float sum = 0.0f;
            for (int b = 0; b < numBins; ++b) {
                sum += hist[b];
                hist[b] = static_cast<int>(sum);
            }
        }
    }

    // Precompute tx0, tx1, tx_weight for all x
    std::vector<int> tx0_arr(width);
    std::vector<int> tx1_arr(width);
    std::vector<float> tx_weight_arr(width);
    for (int x = 0; x < width; ++x) {
        float fx = static_cast<float>(x) / tileSizeX - 0.5f;
        int tx = std::max(0, std::min(gridX - 1, static_cast<int>(std::floor(fx))));
        tx0_arr[x] = tx;
        tx1_arr[x] = std::min(gridX - 1, tx + 1);
        tx_weight_arr[x] = std::max(0.0f, std::min(1.0f, fx - tx));
    }

    // Precompute tile sizes
    std::vector<int> tilePixelsList(gridX * gridY);
    for (int ty = 0; ty < gridY; ++ty) {
        for (int tx = 0; tx < gridX; ++tx) {
            int xStart = tx * tileSizeX;
            int yStart = ty * tileSizeY;
            int xEnd = (tx == gridX - 1) ? width : xStart + tileSizeX;
            int yEnd = (ty == gridY - 1) ? height : yStart + tileSizeY;
            tilePixelsList[ty * gridX + tx] = (xEnd - xStart) * (yEnd - yStart);
        }
    }

    // 2. Interpolate for each pixel in parallel (row-wise)
    #pragma omp parallel for schedule(static)
    for (int y = 0; y < height; ++y) {
        float fy = static_cast<float>(y) / tileSizeY - 0.5f;
        int ty = std::max(0, std::min(gridY - 1, static_cast<int>(std::floor(fy))));
        float ty_weight = std::max(0.0f, std::min(1.0f, fy - ty));
        int ty0 = ty;
        int ty1 = std::min(gridY - 1, ty + 1);

        for (int x = 0; x < width; ++x) {
            float tx_weight = tx_weight_arr[x];
            int tx0 = tx0_arr[x];
            int tx1 = tx1_arr[x];

            float val = src[y * width + x];
            if (!std::isfinite(val)) val = 0.0f;
            int bin = std::max(0, std::min(numBins - 1, static_cast<int>(val * (numBins - 1))));

            int idx00 = ty0 * gridX + tx0;
            int idx10 = ty0 * gridX + tx1;
            int idx01 = ty1 * gridX + tx0;
            int idx11 = ty1 * gridX + tx1;

            float cdf00 = static_cast<float>(histograms[idx00][bin]) / static_cast<float>(tilePixelsList[idx00]);
            float cdf10 = static_cast<float>(histograms[idx10][bin]) / static_cast<float>(tilePixelsList[idx10]);
            float cdf01 = static_cast<float>(histograms[idx01][bin]) / static_cast<float>(tilePixelsList[idx01]);
            float cdf11 = static_cast<float>(histograms[idx11][bin]) / static_cast<float>(tilePixelsList[idx11]);

            // Bilinear interpolation of normalized tile CDFs
            float outVal = (1.0f - ty_weight) * ((1.0f - tx_weight) * cdf00 + tx_weight * cdf10) +
                           ty_weight * ((1.0f - tx_weight) * cdf01 + tx_weight * cdf11);
            dst[y * width + x] = std::max(0.0f, std::min(1.0f, outVal));
        }
    }
}

void ImageView::ensureLocalHistComputed() {
    ImageVariant actImg = activeImage();
    float clip = 1.5f;
    if (m_localHistLevel == 1) clip = 3.0f;
    else if (m_localHistLevel == 2) clip = 5.0f;

    auto computePreStretchParams = [](const std::vector<float>& rawSamples, float& B, float& W, float& M) {
        B = 0.0f; W = 1.0f; M = 0.5f;
        if (rawSamples.empty()) return;
        std::vector<float> samples = rawSamples;
        std::sort(samples.begin(), samples.end());
        int bpIdx = static_cast<int>(samples.size() * 0.0001);
        B = samples[bpIdx];
        W = 1.0f;
        if (B >= W) { B = 0.0f; W = 1.0f; }
        int medIdx = static_cast<int>(samples.size() * 0.5);
        float originalMedian = samples[medIdx];
        float med = (originalMedian - B) / (W - B);
        med = std::max(1e-6f, std::min(1.0f - 1e-6f, med));
        float T = 0.25f;
        M = (med * (T - 1.0f)) / (2.0f * med * T - T - med);
        M = std::max(1e-6f, std::min(1.0f - 1e-6f, M));
    };

    if (std::holds_alternative<GrayscaleImagePtr>(actImg)) {
        auto img = std::get<GrayscaleImagePtr>(actImg);
        if (!img || !img->buffer()) return;

        int imgW = img->width();
        int imgH = img->height();
        int totalPixels = imgW * imgH;
        const float* rawData = img->buffer()->data();

        if (isCfaPreviewActive()) {
            if (!m_claheR.empty()) return;
            int bayerMap[2][2];
            fillBayerMap(resolvedCfaPattern(), bayerMap);

            std::vector<float> debR(totalPixels);
            std::vector<float> debG(totalPixels);
            std::vector<float> debB(totalPixels);
            #pragma omp parallel for schedule(static)
            for (int y = 0; y < imgH; ++y) {
                for (int x = 0; x < imgW; ++x) {
                    const int idx = y * imgW + x;
                    sampleBilinearCFA(rawData, imgW, imgH, x, y, bayerMap, debR[idx], debG[idx], debB[idx]);
                }
            }

            m_claheR.resize(totalPixels);
            m_claheG.resize(totalPixels);
            m_claheB.resize(totalPixels);
            std::vector<float> stretched(totalPixels);
            int sampleStep = std::max(1, totalPixels / 20000);

            float bR, wR, mR, bG, wG, mG, bB, wB, mB;
            if (m_channelsLinked) {
                std::vector<float> samples;
                samples.reserve(totalPixels / sampleStep + 1);
                for (int i = 0; i < totalPixels; i += sampleStep) {
                    float val = (debR[i] + debG[i] + debB[i]) / 3.0f;
                    if (std::isfinite(val)) samples.push_back(val);
                }
                float B, W, M;
                computePreStretchParams(samples, B, W, M);
                bR = bG = bB = B;
                wR = wG = wB = W;
                mR = mG = mB = M;
            } else {
                auto sampleChannel = [&](const std::vector<float>& data, float& B, float& W, float& M) {
                    std::vector<float> samples;
                    samples.reserve(totalPixels / sampleStep + 1);
                    for (int i = 0; i < totalPixels; i += sampleStep) {
                        if (std::isfinite(data[i])) samples.push_back(data[i]);
                    }
                    computePreStretchParams(samples, B, W, M);
                };
                sampleChannel(debR, bR, wR, mR);
                sampleChannel(debG, bG, wG, mG);
                sampleChannel(debB, bB, wB, mB);
            }

            if (m_channelsLinked) {
                std::vector<float> strR(totalPixels), strG(totalPixels), strB(totalPixels);
                std::vector<float> lumIn(totalPixels), lumOut(totalPixels);
                #pragma omp parallel for
                for (int i = 0; i < totalPixels; ++i) {
                    float r = applyMTF(debR[i], bR, wR, mR);
                    float g = applyMTF(debG[i], bG, wG, mG);
                    float b = applyMTF(debB[i], bB, wB, mB);
                    strR[i] = r; strG[i] = g; strB[i] = b;
                    lumIn[i] = 0.2126f * r + 0.7152f * g + 0.0722f * b;
                }
                runFastCLAHE(lumIn.data(), lumOut.data(), imgW, imgH, 8, 8, clip);
                #pragma omp parallel for
                for (int i = 0; i < totalPixels; ++i) {
                    if (lumIn[i] > 1e-6f) {
                        float gain = lumOut[i] / lumIn[i];
                        m_claheR[i] = std::max(0.0f, std::min(1.0f, strR[i] * gain));
                        m_claheG[i] = std::max(0.0f, std::min(1.0f, strG[i] * gain));
                        m_claheB[i] = std::max(0.0f, std::min(1.0f, strB[i] * gain));
                    } else {
                        m_claheR[i] = m_claheG[i] = m_claheB[i] = lumOut[i];
                    }
                }
            } else {
                #pragma omp parallel for
                for (int i = 0; i < totalPixels; ++i) {
                    stretched[i] = applyMTF(debR[i], bR, wR, mR);
                }
                runFastCLAHE(stretched.data(), m_claheR.data(), imgW, imgH, 8, 8, clip);

                #pragma omp parallel for
                for (int i = 0; i < totalPixels; ++i) {
                    stretched[i] = applyMTF(debG[i], bG, wG, mG);
                }
                runFastCLAHE(stretched.data(), m_claheG.data(), imgW, imgH, 8, 8, clip);

                #pragma omp parallel for
                for (int i = 0; i < totalPixels; ++i) {
                    stretched[i] = applyMTF(debB[i], bB, wB, mB);
                }
                runFastCLAHE(stretched.data(), m_claheB.data(), imgW, imgH, 8, 8, clip);
            }
            return;
        }

        if (!m_claheGray.empty()) return;
        m_claheGray.resize(totalPixels);
        std::vector<float> stretched(totalPixels);

        int sampleStep = std::max(1, totalPixels / 20000);
        std::vector<float> samples;
        samples.reserve(totalPixels / sampleStep + 1);
        for (int i = 0; i < totalPixels; i += sampleStep) {
            float val = rawData[i];
            if (std::isfinite(val)) samples.push_back(val);
        }
        float B, W, M;
        computePreStretchParams(samples, B, W, M);

        #pragma omp parallel for
        for (int i = 0; i < totalPixels; ++i) {
            stretched[i] = applyMTF(rawData[i], B, W, M);
        }
        runFastCLAHE(stretched.data(), m_claheGray.data(), imgW, imgH, 8, 8, clip);
    } else if (std::holds_alternative<RGBImagePtr>(actImg)) {
        auto img = std::get<RGBImagePtr>(actImg);
        if (!img || !img->r() || !img->g() || !img->b() || !m_claheR.empty()) return;

        int imgW = img->width();
        int imgH = img->height();
        int totalPixels = imgW * imgH;
        const float* origR = img->r()->buffer()->data();
        const float* origG = img->g()->buffer()->data();
        const float* origB = img->b()->buffer()->data();

        m_claheR.resize(totalPixels);
        m_claheG.resize(totalPixels);
        m_claheB.resize(totalPixels);
        std::vector<float> stretched(totalPixels);
        int sampleStep = std::max(1, totalPixels / 20000);

        float bR, wR, mR, bG, wG, mG, bB, wB, mB;
        if (m_channelsLinked) {
            std::vector<float> samples;
            samples.reserve(totalPixels / sampleStep + 1);
            for (int i = 0; i < totalPixels; i += sampleStep) {
                float val = (origR[i] + origG[i] + origB[i]) / 3.0f;
                if (std::isfinite(val)) samples.push_back(val);
            }
            float B, W, M;
            computePreStretchParams(samples, B, W, M);
            bR = bG = bB = B;
            wR = wG = wB = W;
            mR = mG = mB = M;
        } else {
            auto sampleChannel = [&](const float* data, float& B, float& W, float& M) {
                std::vector<float> samples;
                samples.reserve(totalPixels / sampleStep + 1);
                for (int i = 0; i < totalPixels; i += sampleStep) {
                    if (std::isfinite(data[i])) samples.push_back(data[i]);
                }
                computePreStretchParams(samples, B, W, M);
            };
            sampleChannel(origR, bR, wR, mR);
            sampleChannel(origG, bG, wG, mG);
            sampleChannel(origB, bB, wB, mB);
        }

        if (m_channelsLinked) {
            std::vector<float> strR(totalPixels), strG(totalPixels), strB(totalPixels);
            std::vector<float> lumIn(totalPixels), lumOut(totalPixels);
            #pragma omp parallel for
            for (int i = 0; i < totalPixels; ++i) {
                float r = applyMTF(origR[i], bR, wR, mR);
                float g = applyMTF(origG[i], bG, wG, mG);
                float b = applyMTF(origB[i], bB, wB, mB);
                strR[i] = r; strG[i] = g; strB[i] = b;
                lumIn[i] = 0.2126f * r + 0.7152f * g + 0.0722f * b;
            }
            runFastCLAHE(lumIn.data(), lumOut.data(), imgW, imgH, 8, 8, clip);
            #pragma omp parallel for
            for (int i = 0; i < totalPixels; ++i) {
                if (lumIn[i] > 1e-6f) {
                    float gain = lumOut[i] / lumIn[i];
                    m_claheR[i] = std::max(0.0f, std::min(1.0f, strR[i] * gain));
                    m_claheG[i] = std::max(0.0f, std::min(1.0f, strG[i] * gain));
                    m_claheB[i] = std::max(0.0f, std::min(1.0f, strB[i] * gain));
                } else {
                    m_claheR[i] = m_claheG[i] = m_claheB[i] = lumOut[i];
                }
            }
        } else {
            #pragma omp parallel for
            for (int i = 0; i < totalPixels; ++i) {
                stretched[i] = applyMTF(origR[i], bR, wR, mR);
            }
            runFastCLAHE(stretched.data(), m_claheR.data(), imgW, imgH, 8, 8, clip);

            #pragma omp parallel for
            for (int i = 0; i < totalPixels; ++i) {
                stretched[i] = applyMTF(origG[i], bG, wG, mG);
            }
            runFastCLAHE(stretched.data(), m_claheG.data(), imgW, imgH, 8, 8, clip);

            #pragma omp parallel for
            for (int i = 0; i < totalPixels; ++i) {
                stretched[i] = applyMTF(origB[i], bB, wB, mB);
            }
            runFastCLAHE(stretched.data(), m_claheB.data(), imgW, imgH, 8, 8, clip);
        }
    }
}

void ImageView::setStretchParams(double b, double w, double m, int channel) {
    if (m_channelsLinked) {
        m_blackpoint.fill(b);
        m_whitepoint.fill(w);
        m_midpoint.fill(m);
    } else {
        int ch = std::clamp(channel, 0, 2);
        m_blackpoint[ch] = b;
        m_whitepoint[ch] = w;
        m_midpoint[ch] = m;
    }
    
    if (m_displayMode == Normal) {
        m_displayMode = Stretch;
    }
    
    updateLUT(); // Precompute LUT with new parameters
    updateView();
    emit stretchParamsChanged(m_blackpoint, m_whitepoint, m_midpoint);
}

void ImageView::setStretchParams(const std::array<double, 3>& b, const std::array<double, 3>& w, const std::array<double, 3>& m) {
    if (m_channelsLinked) {
        m_blackpoint.fill(b[0]);
        m_whitepoint.fill(w[0]);
        m_midpoint.fill(m[0]);
    } else {
        m_blackpoint = b;
        m_whitepoint = w;
        m_midpoint = m;
    }
    
    if (m_displayMode == Normal) {
        m_displayMode = Stretch;
    }
    
    updateLUT(); // Precompute LUT with new parameters
    updateView();
    emit stretchParamsChanged(m_blackpoint, m_whitepoint, m_midpoint);
}

void ImageView::setChannelsLinked(bool linked) {
    if (m_channelsLinked != linked) {
        m_channelsLinked = linked;
        if (m_displayMode == LocalHist) {
            clearCLAHE();
            updateView();
        } else if (linked) {
            // Re-sync all to channel 0
            m_blackpoint.fill(m_blackpoint[0]);
            m_whitepoint.fill(m_whitepoint[0]);
            m_midpoint.fill(m_midpoint[0]);
            emit stretchParamsChanged(m_blackpoint, m_whitepoint, m_midpoint);
            updateLUT();
            updateView();
        }
        emit channelsLinkedChanged(m_channelsLinked);
    }
}

void ImageView::setPreviewImage(const ImageVariant& previewImage) {
    m_previewImage = previewImage;
    clearCLAHE();
    updateView();
}

void ImageView::clearPreviewImage() {
    m_previewImage = ImageVariant();
    clearCLAHE();
    updateView();
}

void ImageView::setLivePreview(const std::vector<std::vector<unsigned char>>& liveLut,
                               const std::vector<unsigned char>& liveSatLut,
                               const std::vector<unsigned char>& liveLumLut) {
    m_livePreviewLut = liveLut;
    m_livePreviewSatLut = liveSatLut;
    m_livePreviewLumLut = liveLumLut;
    updateView();
}

void ImageView::clearLivePreview() {
    m_livePreviewLut.clear();
    m_livePreviewSatLut.clear();
    m_livePreviewLumLut.clear();
    updateView();
}

bool ImageView::hasLivePreview() const {
    return m_livePreviewLut.size() == 3 && !m_livePreviewLut[0].empty();
}

ImageVariant ImageView::activeImage() const {
    if (hasPreviewImage()) return m_previewImage;
    return m_currentImage;
}

void ImageView::applyLivePreviewToPixel(float& r, float& g, float& b) const {
    if (!hasLivePreview()) return;
    int idxR = qBound(0, static_cast<int>(r * 65535.0f), 65535);
    int idxG = qBound(0, static_cast<int>(g * 65535.0f), 65535);
    int idxB = qBound(0, static_cast<int>(b * 65535.0f), 65535);
    r = m_livePreviewLut[0][idxR] / 255.0f;
    g = m_livePreviewLut[1][idxG] / 255.0f;
    b = m_livePreviewLut[2][idxB] / 255.0f;

    // Apply luminance LUT and/or saturation LUT in HSL space
    if (!m_livePreviewLumLut.empty() || !m_livePreviewSatLut.empty()) {
        float h, s, l;
        StretchingAlgorithm::rgbToHsl(r, g, b, h, s, l);
        if (!m_livePreviewLumLut.empty()) {
            int lumIdx = qBound(0, static_cast<int>(l * 65535.0f), 65535);
            l = m_livePreviewLumLut[lumIdx] / 255.0f;
        }
        if (!m_livePreviewSatLut.empty()) {
            int satIdx = qBound(0, static_cast<int>(s * 65535.0f), 65535);
            s = m_livePreviewSatLut[satIdx] / 255.0f;
        }
        StretchingAlgorithm::hslToRgb(h, s, l, r, g, b);
    }
}

float ImageView::applyLivePreviewToGrayscale(float val) const {
    if (!hasLivePreview()) return val;
    int idx = qBound(0, static_cast<int>(val * 65535.0f), 65535);
    return m_livePreviewLut[0][idx] / 255.0f;
}

void ImageView::updateLUT() {
    m_lut.assign(3, std::vector<unsigned char>(65536));
    
    for (int c = 0; c < 3; ++c) {
        float B = static_cast<float>(m_blackpoint[c]);
        float W = static_cast<float>(m_whitepoint[c]);
        float M = static_cast<float>(m_midpoint[c]);
        
        for (int i = 0; i < 65536; ++i) {
            float v = static_cast<float>(i) / 65535.0f;
            float stretched = applyMTF(v, B, W, M);
            m_lut[c][i] = static_cast<unsigned char>(qBound(0.0f, stretched * 255.0f, 255.0f));
        }
    }
}

void ImageView::runAutostretch() {
    int width = 0;
    int height = 0;
    ImageVariant actImg = activeImage();

    if (std::holds_alternative<GrayscaleImagePtr>(actImg)) {
        auto img = std::get<GrayscaleImagePtr>(actImg);
        if (!img) return;
        width = img->width();
        height = img->height();
    } else if (std::holds_alternative<RGBImagePtr>(actImg)) {
        auto img = std::get<RGBImagePtr>(actImg);
        if (!img) return;
        width = img->width();
        height = img->height();
    } else {
        return;
    }

    int totalPixels = width * height;
    int sampleStep = std::max(1, totalPixels / 20000);

    double T = 0.25;
    if (m_autoStretchLevel == 0) {
        T = 0.0625;
    } else if (m_autoStretchLevel == 1) {
        T = 0.125;
    }

    auto computeStretch = [&](const std::vector<float>& samples, double& outBp, double& outWp, double& outMp, double& outMedian) {
        if (samples.empty()) return;
        std::vector<float> sortedSamples = samples;
        std::sort(sortedSamples.begin(), sortedSamples.end());

        int bpIdx = static_cast<int>(sortedSamples.size() * 0.0001);
        double bp = sortedSamples[bpIdx];
        double wp = 1.0;

        if (bp >= wp) {
            bp = 0.0;
            wp = 1.0;
        }

        int medIdx = static_cast<int>(sortedSamples.size() * 0.5);
        double originalMedian = sortedSamples[medIdx];
        double med = (originalMedian - bp) / (wp - bp);
        med = std::max(1e-6, std::min(1.0 - 1e-6, med));

        double mp = (med * (T - 1.0)) / (2.0 * med * T - T - med);
        mp = std::max(1e-6, std::min(1.0 - 1e-6, mp));

        outBp = bp;
        outWp = wp;
        outMp = mp;
        outMedian = med;
    };

    const bool cfaActive = isCfaPreviewActive();

    if (m_channelsLinked || (std::holds_alternative<GrayscaleImagePtr>(actImg) && !cfaActive)) {
        std::vector<float> samples;
        samples.reserve(totalPixels / sampleStep + 1);

        if (std::holds_alternative<GrayscaleImagePtr>(actImg)) {
            const float* src = std::get<GrayscaleImagePtr>(actImg)->buffer()->data();
            for (int i = 0; i < totalPixels; i += sampleStep) {
                float val = applyLivePreviewToGrayscale(src[i]);
                if (!std::isnan(val)) samples.push_back(val);
            }
        } else {
            auto rgb = std::get<RGBImagePtr>(actImg);
            const float* rData = rgb->r()->buffer()->data();
            const float* gData = rgb->g()->buffer()->data();
            const float* bData = rgb->b()->buffer()->data();
            for (int i = 0; i < totalPixels; i += sampleStep) {
                float r = rData[i];
                float g = gData[i];
                float b = bData[i];
                applyLivePreviewToPixel(r, g, b);
                float val = (r + g + b) / 3.0f;
                if (!std::isnan(val)) samples.push_back(val);
            }
        }
        
        double bp, wp, mp, med;
        computeStretch(samples, bp, wp, mp, med);
        m_blackpoint.fill(bp);
        m_whitepoint.fill(wp);
        m_midpoint.fill(mp);
    } else if (cfaActive) {
        std::vector<float> rSamples, gSamples, bSamples;
        const float* src = std::get<GrayscaleImagePtr>(actImg)->buffer()->data();
        int bayerMap[2][2];
        fillBayerMap(resolvedCfaPattern(), bayerMap);

        // Step over 2x2 Bayer blocks to guarantee balanced R/G/B sampling with no parity aliasing
        const int blocksX = std::max(1, width / 2);
        const int blocksY = std::max(1, height / 2);
        const int totalBlocks = blocksX * blocksY;
        const int blockStep = std::max(1, totalBlocks / 20000);
        rSamples.reserve(totalBlocks / blockStep + 1);
        gSamples.reserve((totalBlocks / blockStep + 1) * 2);
        bSamples.reserve(totalBlocks / blockStep + 1);

        for (int bi = 0; bi < totalBlocks; bi += blockStep) {
            const int bx = (bi % blocksX) * 2;
            const int by = (bi / blocksX) * 2;
            for (int dy = 0; dy < 2 && (by + dy) < height; ++dy) {
                const int rowOff = (by + dy) * width;
                for (int dx = 0; dx < 2 && (bx + dx) < width; ++dx) {
                    float val = applyLivePreviewToGrayscale(src[rowOff + bx + dx]);
                    if (std::isnan(val)) continue;
                    const int c = bayerMap[dy][dx];
                    if (c == 0) rSamples.push_back(val);
                    else if (c == 1) gSamples.push_back(val);
                    else bSamples.push_back(val);
                }
            }
        }

        double medR = 0.5, medG = 0.5, medB = 0.5;
        computeStretch(rSamples, m_blackpoint[0], m_whitepoint[0], m_midpoint[0], medR);
        computeStretch(gSamples, m_blackpoint[1], m_whitepoint[1], m_midpoint[1], medG);
        computeStretch(bSamples, m_blackpoint[2], m_whitepoint[2], m_midpoint[2], medB);
    } else {
        std::vector<float> rSamples, gSamples, bSamples;
        rSamples.reserve(totalPixels / sampleStep + 1);
        gSamples.reserve(totalPixels / sampleStep + 1);
        bSamples.reserve(totalPixels / sampleStep + 1);

        auto rgb = std::get<RGBImagePtr>(actImg);
        const float* rData = rgb->r()->buffer()->data();
        const float* gData = rgb->g()->buffer()->data();
        const float* bData = rgb->b()->buffer()->data();
        for (int i = 0; i < totalPixels; i += sampleStep) {
            float r = rData[i];
            float g = gData[i];
            float b = bData[i];
            applyLivePreviewToPixel(r, g, b);
            if (!std::isnan(r)) rSamples.push_back(r);
            if (!std::isnan(g)) gSamples.push_back(g);
            if (!std::isnan(b)) bSamples.push_back(b);
        }
        
        double medR, medG, medB;
        computeStretch(rSamples, m_blackpoint[0], m_whitepoint[0], m_midpoint[0], medR);
        computeStretch(gSamples, m_blackpoint[1], m_whitepoint[1], m_midpoint[1], medG);
        computeStretch(bSamples, m_blackpoint[2], m_whitepoint[2], m_midpoint[2], medB);
    }

    m_displayMode = Autostretch;

    updateLUT(); // Precompute LUT for autostretch parameters
    updateView();
    emit stretchParamsChanged(m_blackpoint, m_whitepoint, m_midpoint);
}

std::vector<std::vector<int>> ImageView::getHistogram(int bins) const {
    std::vector<std::vector<int>> hists;
    if (m_updatesSuspended) return hists;
    
    int width = 0, height = 0;
    ImageVariant actImg = activeImage();

    const bool cfaActive = isCfaPreviewActive();
    if (std::holds_alternative<GrayscaleImagePtr>(actImg)) {
        auto img = std::get<GrayscaleImagePtr>(actImg);
        if (!img) return hists;
        width = img->width();
        height = img->height();
        if (cfaActive) {
            hists.assign(4, std::vector<int>(bins, 0)); // L, R, G, B
        } else {
            hists.push_back(std::vector<int>(bins, 0));
        }
    } else if (std::holds_alternative<RGBImagePtr>(actImg)) {
        auto img = std::get<RGBImagePtr>(actImg);
        if (!img) return hists;
        width = img->width();
        height = img->height();
        hists.assign(4, std::vector<int>(bins, 0)); // L, R, G, B
    } else {
        return hists;
    }

    int totalPixels = width * height;
    int sampleStep = std::max(1, totalPixels / 50000);

    if (std::holds_alternative<GrayscaleImagePtr>(actImg)) {
        const float* src = std::get<GrayscaleImagePtr>(actImg)->buffer()->data();
        if (cfaActive) {
            int bayerMap[2][2];
            fillBayerMap(resolvedCfaPattern(), bayerMap);
            const int blocksX = std::max(1, width / 2);
            const int blocksY = std::max(1, height / 2);
            const int totalBlocks = blocksX * blocksY;
            const int blockStep = std::max(1, totalBlocks / 50000);

            for (int bi = 0; bi < totalBlocks; bi += blockStep) {
                const int bx = (bi % blocksX) * 2;
                const int by = (bi / blocksX) * 2;
                float rSum = 0.0f, gSum = 0.0f, bSum = 0.0f;
                int rCnt = 0, gCnt = 0, bCnt = 0;
                for (int dy = 0; dy < 2 && (by + dy) < height; ++dy) {
                    const int rowOff = (by + dy) * width;
                    for (int dx = 0; dx < 2 && (bx + dx) < width; ++dx) {
                        float val = applyLivePreviewToGrayscale(src[rowOff + bx + dx]);
                        if (std::isnan(val)) continue;
                        const int c = bayerMap[dy][dx];
                        if (c == 0) { rSum += val; ++rCnt; }
                        else if (c == 1) { gSum += val; ++gCnt; }
                        else { bSum += val; ++bCnt; }
                    }
                }
                if (rCnt > 0 && gCnt > 0 && bCnt > 0) {
                    float r = rSum / rCnt;
                    float g = gSum / gCnt;
                    float b = bSum / bCnt;
                    int binR = std::max(0, std::min(bins - 1, static_cast<int>(r * (bins - 1))));
                    int binG = std::max(0, std::min(bins - 1, static_cast<int>(g * (bins - 1))));
                    int binB = std::max(0, std::min(bins - 1, static_cast<int>(b * (bins - 1))));
                    int binL = std::max(0, std::min(bins - 1, static_cast<int>(((r + g + b) / 3.0f) * (bins - 1))));
                    hists[0][binL]++;
                    hists[1][binR]++;
                    hists[2][binG]++;
                    hists[3][binB]++;
                }
            }
        } else {
            for (int i = 0; i < totalPixels; i += sampleStep) {
                float val = applyLivePreviewToGrayscale(src[i]);
                if (!std::isnan(val)) {
                    int bin = std::max(0, std::min(bins - 1, static_cast<int>(val * (bins - 1))));
                    hists[0][bin]++;
                }
            }
        }
    } else {
        auto rgb = std::get<RGBImagePtr>(actImg);
        const float* rData = rgb->r()->buffer()->data();
        const float* gData = rgb->g()->buffer()->data();
        const float* bData = rgb->b()->buffer()->data();
        for (int i = 0; i < totalPixels; i += sampleStep) {
            float r = rData[i];
            float g = gData[i];
            float b = bData[i];
            applyLivePreviewToPixel(r, g, b);
            
            if (!std::isnan(r) && !std::isnan(g) && !std::isnan(b)) {
                int binR = std::max(0, std::min(bins - 1, static_cast<int>(r * (bins - 1))));
                int binG = std::max(0, std::min(bins - 1, static_cast<int>(g * (bins - 1))));
                int binB = std::max(0, std::min(bins - 1, static_cast<int>(b * (bins - 1))));
                int binL = std::max(0, std::min(bins - 1, static_cast<int>(((r+g+b)/3.0f) * (bins - 1))));
                hists[0][binL]++;
                hists[1][binR]++;
                hists[2][binG]++;
                hists[3][binB]++;
            }
        }
    }

    return hists;
}

void ImageView::zoomIn() {
    m_zoomFactor *= 1.2;
    scale(1.2, 1.2);
}

void ImageView::zoomOut() {
    m_zoomFactor /= 1.2;
    scale(1.0 / 1.2, 1.0 / 1.2);
}

void ImageView::resetZoom() {
    resetTransform();
    m_zoomFactor = 1.0;
}

bool ImageView::fitToWindow() {
    int imgW = 0, imgH = 0;
    ImageVariant actImg = activeImage();
    if (std::holds_alternative<GrayscaleImagePtr>(actImg)) {
        auto img = std::get<GrayscaleImagePtr>(actImg);
        if (img) { imgW = img->width(); imgH = img->height(); }
    } else if (std::holds_alternative<RGBImagePtr>(actImg)) {
        auto img = std::get<RGBImagePtr>(actImg);
        if (img) { imgW = img->width(); imgH = img->height(); }
    }
    
    if (imgW <= 0 || imgH <= 0) return false;
    
    int vpW = viewport()->width();
    int vpH = viewport()->height();
    if (vpW <= 100 || vpH <= 100) return false;
    
    resetTransform();
    double scaleX = static_cast<double>(vpW) / imgW;
    double scaleY = static_cast<double>(vpH) / imgH;
    double factor = std::min(scaleX, scaleY);
    
    scale(factor, factor);
    m_zoomFactor = factor;
    return true;
}

QJsonObject ImageView::serializeViewState() const {
    QJsonObject obj;
    // Display mode
    obj["display_mode"] = static_cast<int>(m_displayMode);
    obj["channel_mode"] = static_cast<int>(m_channelMode);
    obj["cfa_preview_mode"] = static_cast<int>(m_cfaPreviewMode);
    obj["cfa_pattern_override"] = QString::fromStdString(m_cfaPatternOverride);
    QJsonArray bpArr, wpArr, mpArr;
    for(int i = 0; i < 3; ++i) {
        bpArr.append(m_blackpoint[i]);
        wpArr.append(m_whitepoint[i]);
        mpArr.append(m_midpoint[i]);
    }
    obj["blackpoint"] = bpArr;
    obj["whitepoint"] = wpArr;
    obj["midpoint"] = mpArr;
    obj["channels_linked"] = m_channelsLinked;
    obj["auto_stretch_level"] = m_autoStretchLevel;
    obj["local_hist_level"] = m_localHistLevel;
    // Zoom transform (QTransform 6 components)
    QTransform t = transform();
    obj["zoom_m11"] = t.m11();
    obj["zoom_m12"] = t.m12();
    obj["zoom_m21"] = t.m21();
    obj["zoom_m22"] = t.m22();
    obj["zoom_dx"]  = t.dx();
    obj["zoom_dy"]  = t.dy();
    // Scroll positions
    obj["scroll_h"] = horizontalScrollBar()->value();
    obj["scroll_v"] = verticalScrollBar()->value();
    return obj;
}

void ImageView::restoreViewState(const QJsonObject& obj) {
    if (obj.contains("cfa_pattern_override"))
        setCfaPatternOverride(obj["cfa_pattern_override"].toString().toStdString());
    if (obj.contains("cfa_preview_mode"))
        setCfaPreviewMode(static_cast<CfaPreviewMode>(std::clamp(obj["cfa_preview_mode"].toInt(), 0, 2)));
    if (obj.contains("display_mode"))
        setDisplayMode(static_cast<DisplayMode>(obj["display_mode"].toInt()));
    if (obj.contains("channel_mode"))
        setChannelMode(static_cast<ChannelMode>(obj["channel_mode"].toInt()));
    if (obj.contains("channels_linked"))
        setChannelsLinked(obj["channels_linked"].toBool(true));
    if (obj.contains("blackpoint") && obj.contains("whitepoint") && obj.contains("midpoint")) {
        if (obj["blackpoint"].isArray()) {
            QJsonArray bpArr = obj["blackpoint"].toArray();
            QJsonArray wpArr = obj["whitepoint"].toArray();
            QJsonArray mpArr = obj["midpoint"].toArray();
            for(int i=0; i<3 && i<bpArr.size(); ++i) {
                m_blackpoint[i] = bpArr[i].toDouble();
                m_whitepoint[i] = wpArr[i].toDouble();
                m_midpoint[i] = mpArr[i].toDouble();
            }
        } else {
            double b = obj["blackpoint"].toDouble();
            double w = obj["whitepoint"].toDouble();
            double m = obj["midpoint"].toDouble();
            m_blackpoint.fill(b);
            m_whitepoint.fill(w);
            m_midpoint.fill(m);
        }
        setStretchParams(m_blackpoint[0], m_whitepoint[0], m_midpoint[0], 0);
    }
    if (obj.contains("auto_stretch_level"))
        setAutoStretchLevel(obj["auto_stretch_level"].toInt());
    if (obj.contains("local_hist_level"))
        setLocalHistLevel(obj["local_hist_level"].toInt());
    // Restore zoom transform
    if (obj.contains("zoom_m11")) {
        QTransform t(
            obj["zoom_m11"].toDouble(), obj["zoom_m12"].toDouble(),
            obj["zoom_m21"].toDouble(), obj["zoom_m22"].toDouble(),
            obj["zoom_dx"].toDouble(),  obj["zoom_dy"].toDouble());
        setTransform(t);
        m_zoomFactor = t.m11(); // approximate isotropic scale
    }
    // Restore scroll positions after the event loop settles
    if (obj.contains("scroll_h") || obj.contains("scroll_v")) {
        int sh = obj["scroll_h"].toInt();
        int sv = obj["scroll_v"].toInt();
        QTimer::singleShot(0, this, [this, sh, sv]() {
            horizontalScrollBar()->setValue(sh);
            verticalScrollBar()->setValue(sv);
        });
    }
}

void ImageView::resizeEvent(QResizeEvent* event) {
    QGraphicsView::resizeEvent(event);
    if (m_fitOnNextResize) {
        if (fitToWindow()) {
            m_fitOnNextResize = false;
        }
    }
}

void ImageView::showEvent(QShowEvent* event) {
    QGraphicsView::showEvent(event);
    if (m_fitOnNextResize) {
        if (fitToWindow()) {
            m_fitOnNextResize = false;
        }
    }
}

void ImageView::wheelEvent(QWheelEvent* event) {
    if (event->angleDelta().y() > 0) {
        zoomIn();
    } else {
        zoomOut();
    }
    event->accept();
}

void ImageView::mousePressEvent(QMouseEvent* event) {
    if (m_bgeMode && (event->button() == Qt::LeftButton || event->button() == Qt::RightButton) && (event->modifiers() & Qt::ControlModifier)) {
        QPointF scenePos = mapToScene(event->pos());
        QSize imgSz = currentImageSize();
        if (scenePos.x() >= 0 && scenePos.x() < imgSz.width() && scenePos.y() >= 0 && scenePos.y() < imgSz.height()) {
            auto pts = getBgeControlPoints();
            auto nearestIt = pts.end();
            double minDistSq = std::numeric_limits<double>::infinity();
            for (auto it = pts.begin(); it != pts.end(); ++it) {
                const double dx = it->first - scenePos.x();
                const double dy = it->second - scenePos.y();
                const double distSq = dx * dx + dy * dy;
                if (distSq < minDistSq) {
                    minDistSq = distSq;
                    nearestIt = it;
                }
            }

            if (event->button() == Qt::LeftButton) {
                const double minSpacing = bgeControlPointSize();
                if (nearestIt == pts.end() || minDistSq >= minSpacing * minSpacing) {
                    pts.push_back({scenePos.x(), scenePos.y()});
                    setBgeControlPoints(pts);
                    setShowBgeControlPoints(true, true);
                    viewport()->update();
                }
                event->accept();
                return;
            } else if (event->button() == Qt::RightButton) {
                if (nearestIt != pts.end()) {
                    pts.erase(nearestIt);
                    setBgeControlPoints(pts);
                    if (!pts.empty()) {
                        setShowBgeControlPoints(true, true);
                    }
                    viewport()->update();
                }
                event->accept();
                return;
            }
        }
    }

    if (event->button() == Qt::LeftButton && (event->modifiers() & Qt::ShiftModifier)) {
        QPointF scenePos = mapToScene(event->pos());
        ResizeHandle handle = getResizeHandleAt(scenePos);
        if (handle != HandleNone) {
            m_isResizing = true;
            m_activeHandle = handle;
            event->accept();
        } else {
            m_isSelecting = true;
            QSize imgSz = currentImageSize();
            int sx = std::clamp(static_cast<int>(scenePos.x()), 0, imgSz.width());
            int sy = std::clamp(static_cast<int>(scenePos.y()), 0, imgSz.height());
            m_selectionStart = QPoint(sx, sy);
            m_selectionRect = QRect(m_selectionStart, QSize(0, 0));
            m_hasSelection = true;
            emit selectionChanged();
            viewport()->update();
            event->accept();
        }
        return;
    }

    if (event->button() == Qt::LeftButton || event->button() == Qt::MiddleButton) {
        m_isPanning = true;
        m_lastMousePos = event->pos();
        setCursor(Qt::ClosedHandCursor);
        event->accept();
    } else {
        QGraphicsView::mousePressEvent(event);
    }
}

void ImageView::mouseDoubleClickEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton) {
        fitToWindow();
        event->accept();
        return;
    }
    QGraphicsView::mouseDoubleClickEvent(event);
}

void ImageView::mouseReleaseEvent(QMouseEvent* event) {
    if (m_isSelecting) {
        m_isSelecting = false;
        if (m_selectionRect.width() < 4 || m_selectionRect.height() < 4) {
            m_hasSelection = false;
            m_selectionRect = QRect();
        }
        emit selectionChanged();
        viewport()->update();
        event->accept();
        return;
    }
    if (m_isResizing) {
        m_isResizing = false;
        m_activeHandle = HandleNone;
        emit selectionChanged();
        viewport()->update();
        event->accept();
        return;
    }

    if (event->button() == Qt::LeftButton || event->button() == Qt::MiddleButton) {
        m_isPanning = false;
        setCursor(Qt::ArrowCursor);
        event->accept();
    } else {
        QGraphicsView::mouseReleaseEvent(event);
    }
}

void ImageView::mouseMoveEvent(QMouseEvent* event) {
    if (m_updatesSuspended) {
        emit mousePosChanged(-1, -1, false, {});
        QGraphicsView::mouseMoveEvent(event);
        return;
    }

    QPointF scenePos = mapToScene(event->pos());

    if (m_isSelecting) {
        QSize imgSz = currentImageSize();
        int cx = std::clamp(static_cast<int>(scenePos.x()), 0, imgSz.width());
        int cy = std::clamp(static_cast<int>(scenePos.y()), 0, imgSz.height());
        m_selectionRect = QRect(m_selectionStart, QPoint(cx, cy)).normalized();
        viewport()->update();
        event->accept();
        return;
    }

    if (m_isResizing) {
        QSize imgSz = currentImageSize();
        int cx = std::clamp(static_cast<int>(scenePos.x()), 0, imgSz.width());
        int cy = std::clamp(static_cast<int>(scenePos.y()), 0, imgSz.height());

        int left = m_selectionRect.left();
        int right = m_selectionRect.right();
        int top = m_selectionRect.top();
        int bottom = m_selectionRect.bottom();

        switch (m_activeHandle) {
            case HandleTopLeft:
                left = cx;
                top = cy;
                break;
            case HandleTopRight:
                right = cx;
                top = cy;
                break;
            case HandleBottomLeft:
                left = cx;
                bottom = cy;
                break;
            case HandleBottomRight:
                right = cx;
                bottom = cy;
                break;
            case HandleLeft:
                left = cx;
                break;
            case HandleRight:
                right = cx;
                break;
            case HandleTop:
                top = cy;
                break;
            case HandleBottom:
                bottom = cy;
                break;
            default:
                break;
        }

        m_selectionRect = QRect(QPoint(left, top), QPoint(right, bottom)).normalized();
        viewport()->update();
        event->accept();
        return;
    }

    if (m_isPanning) {
        QPoint delta = event->pos() - m_lastMousePos;
        m_lastMousePos = event->pos();
        
        horizontalScrollBar()->setValue(horizontalScrollBar()->value() - delta.x());
        verticalScrollBar()->setValue(verticalScrollBar()->value() - delta.y());
        event->accept();
    } else {
        if (event->modifiers() & Qt::ShiftModifier) {
            ResizeHandle handle = getResizeHandleAt(scenePos);
            updateResizeCursor(handle);
        } else {
            setCursor(Qt::ArrowCursor);
        }
        QGraphicsView::mouseMoveEvent(event);
    }

    // Capture coordinates and pixel values
    int imgW = 0, imgH = 0;
    const float* bufGray = nullptr;
    const float* bufR = nullptr;
    const float* bufG = nullptr;
    const float* bufB = nullptr;
    bool isRGB = false;

    ImageVariant actImg = activeImage();
    if (std::holds_alternative<GrayscaleImagePtr>(actImg)) {
        auto img = std::get<GrayscaleImagePtr>(actImg);
        if (img && img->buffer()) {
            imgW = img->width();
            imgH = img->height();
            bufGray = img->buffer()->data();
        }
    } else if (std::holds_alternative<RGBImagePtr>(actImg)) {
        auto img = std::get<RGBImagePtr>(actImg);
        if (img && img->r() && img->g() && img->b()) {
            imgW = img->width();
            imgH = img->height();
            bufR = img->r()->buffer()->data();
            bufG = img->g()->buffer()->data();
            bufB = img->b()->buffer()->data();
            isRGB = true;
        }
    }

    if (imgW > 0 && imgH > 0) {
        QPointF scenePt = mapToScene(event->pos());
        int sx = static_cast<int>(std::floor(scenePt.x()));
        int sy = static_cast<int>(std::floor(scenePt.y()));

        if (sx >= 0 && sx < imgW && sy >= 0 && sy < imgH) {
            int idx = sy * imgW + sx;
            std::vector<float> values;
            bool reportRGB = isRGB;
            if (isRGB) {
                values = {bufR[idx], bufG[idx], bufB[idx]};
            } else if (isCfaPreviewActive()) {
                int bayerMap[2][2];
                fillBayerMap(resolvedCfaPattern(), bayerMap);
                reportRGB = true;
                if (m_cfaPreviewMode == CfaDebayer) {
                    float r = 0.0f, g = 0.0f, b = 0.0f;
                    sampleBilinearCFA(bufGray, imgW, imgH, sx, sy, bayerMap, r, g, b);
                    values = {r, g, b};
                } else {
                    const int c = bayerMap[sy & 1][sx & 1];
                    const float v = bufGray[idx];
                    values = { (c == 0) ? v : 0.0f, (c == 1) ? v : 0.0f, (c == 2) ? v : 0.0f };
                }
            } else {
                values = {bufGray[idx]};
            }
            emit mousePosChanged(sx, sy, reportRGB, values);
        } else {
            emit mousePosChanged(-1, -1, false, {});
        }
    } else {
        emit mousePosChanged(-1, -1, false, {});
    }
}

void ImageView::updateView() {
    viewport()->update();
}

float ImageView::applyMTF(float v, float B, float W, float M) {
    float y = (v - B) / (W - B);
    y = std::max(0.0f, std::min(1.0f, y));
    
    float denom = (2.0f * M - 1.0f) * y - M;
    if (std::abs(denom) < 1e-6f) {
        denom = (denom >= 0.0f) ? 1e-6f : -1e-6f;
    }
    float z = ((M - 1.0f) * y) / denom;
    return std::max(0.0f, std::min(1.0f, z));
}

QString ImageView::displayModeName() const {
    switch (m_displayMode) {
        case Normal:      return "Linear (Normal)";
        case Stretch:     return "Manual Stretch";
        case Autostretch: return "Autostretch";
        case LocalHist:   return "Local Histogram";
        case CustomLUT:   return "Custom LUT";
    }
    return "Linear (Normal)";
}

ImageVariant ImageView::renderCurrentStretch() {
    ImageVariant srcVar = activeImage();
    if (m_displayMode == Normal) {
        return srcVar;
    }
    if (m_displayMode == LocalHist) {
        return renderLocalHistImage(m_localHistLevel);
    }

    if (std::holds_alternative<GrayscaleImagePtr>(srcVar)) {
        auto src = std::get<GrayscaleImagePtr>(srcVar);
        if (!src || !src->buffer()) return srcVar;
        const int w = src->width();
        const int h = src->height();
        auto out = std::make_shared<GrayscaleImage>(w, h);
        out->metadata() = src->metadata();
        const float* inPtr = src->buffer()->data();
        float* outPtr = out->buffer()->data();
        const float B = static_cast<float>(m_blackpoint[0]);
        const float W = static_cast<float>(m_whitepoint[0]);
        const float M = static_cast<float>(m_midpoint[0]);
        const size_t total = static_cast<size_t>(w) * h;

        #pragma omp parallel for schedule(static)
        for (size_t i = 0; i < total; ++i) {
            float v = inPtr[i];
            outPtr[i] = std::isfinite(v) ? applyMTF(v, B, W, M) : 0.0f;
        }
        return out;
    } else if (std::holds_alternative<RGBImagePtr>(srcVar)) {
        auto src = std::get<RGBImagePtr>(srcVar);
        if (!src || !src->r() || !src->g() || !src->b()) return srcVar;
        const int w = src->width();
        const int h = src->height();
        auto out = std::make_shared<RGBImage>(w, h);
        out->metadata() = src->metadata();
        const float* inR = src->r()->buffer()->data();
        const float* inG = src->g()->buffer()->data();
        const float* inB = src->b()->buffer()->data();
        float* outR = out->r()->buffer()->data();
        float* outG = out->g()->buffer()->data();
        float* outB = out->b()->buffer()->data();
        const float Br = static_cast<float>(m_blackpoint[0]), Wr = static_cast<float>(m_whitepoint[0]), Mr = static_cast<float>(m_midpoint[0]);
        const float Bg = static_cast<float>(m_blackpoint[1]), Wg = static_cast<float>(m_whitepoint[1]), Mg = static_cast<float>(m_midpoint[1]);
        const float Bb = static_cast<float>(m_blackpoint[2]), Wb = static_cast<float>(m_whitepoint[2]), Mb = static_cast<float>(m_midpoint[2]);
        const size_t total = static_cast<size_t>(w) * h;

        #pragma omp parallel for schedule(static)
        for (size_t i = 0; i < total; ++i) {
            outR[i] = std::isfinite(inR[i]) ? applyMTF(inR[i], Br, Wr, Mr) : 0.0f;
            outG[i] = std::isfinite(inG[i]) ? applyMTF(inG[i], Bg, Wg, Mg) : 0.0f;
            outB[i] = std::isfinite(inB[i]) ? applyMTF(inB[i], Bb, Wb, Mb) : 0.0f;
        }
        return out;
    }
    return srcVar;
}

QPixmap ImageView::renderThumbnail(const QSize& maxSize) const {
    if (maxSize.width() <= 0 || maxSize.height() <= 0) return QPixmap();

    ImageVariant srcVar = activeImage();
    int w = 0, h = 0;
    bool isGray = false;
    GrayscaleImagePtr grayImg;
    RGBImagePtr rgbImg;

    if (std::holds_alternative<GrayscaleImagePtr>(srcVar)) {
        grayImg = std::get<GrayscaleImagePtr>(srcVar);
        if (!grayImg || !grayImg->buffer()) return QPixmap();
        w = grayImg->width();
        h = grayImg->height();
        isGray = true;
    } else if (std::holds_alternative<RGBImagePtr>(srcVar)) {
        rgbImg = std::get<RGBImagePtr>(srcVar);
        if (!rgbImg || !rgbImg->r() || !rgbImg->g() || !rgbImg->b()) return QPixmap();
        w = rgbImg->width();
        h = rgbImg->height();
        isGray = false;
    } else {
        return QPixmap();
    }

    if (w <= 0 || h <= 0) return QPixmap();

    const double scale = std::min(static_cast<double>(maxSize.width()) / w,
                                  static_cast<double>(maxSize.height()) / h);
    const int tw = std::max(1, static_cast<int>(std::round(w * scale)));
    const int th = std::max(1, static_cast<int>(std::round(h * scale)));

    auto mtfFn = [](float v, float B, float W, float M) -> float {
        if (!std::isfinite(v)) return 0.0f;
        float norm = (v - B) / std::max(1e-7f, W - B);
        norm = std::clamp(norm, 0.0f, 1.0f);
        if (norm <= 0.0f) return 0.0f;
        if (norm >= 1.0f) return 1.0f;
        float denom = (2.0f * M - 1.0f) * norm - M;
        if (std::abs(denom) < 1e-7f) return norm;
        return std::clamp(((M - 1.0f) * norm) / denom, 0.0f, 1.0f);
    };

    // Use last display mode if shown/configured; otherwise auto-stretch (next mode) so linear images aren't black.
    DisplayMode effMode = m_displayMode;
    std::array<float, 3> bp = {static_cast<float>(m_blackpoint[0]),
                               static_cast<float>(m_blackpoint[1]),
                               static_cast<float>(m_blackpoint[2])};
    std::array<float, 3> wp = {static_cast<float>(m_whitepoint[0]),
                               static_cast<float>(m_whitepoint[1]),
                               static_cast<float>(m_whitepoint[2])};
    std::array<float, 3> mp = {static_cast<float>(m_midpoint[0]),
                               static_cast<float>(m_midpoint[1]),
                               static_cast<float>(m_midpoint[2])};

    const bool useFallbackAutostretch = (!m_hasShownDisplayMode && m_displayMode == Normal);
    if (useFallbackAutostretch) {
        effMode = Autostretch;
        const int totalPixels = w * h;
        const int sampleStep = std::max(1, totalPixels / 12000);
        const double T = 0.0625;

        auto calcChannelStretch = [&](const float* ptr, float& outB, float& outW, float& outM) {
            std::vector<float> samples;
            samples.reserve(totalPixels / sampleStep + 1);
            for (int i = 0; i < totalPixels; i += sampleStep) {
                float val = ptr[i];
                if (std::isfinite(val)) samples.push_back(val);
            }
            if (samples.empty()) { outB = 0.0f; outW = 1.0f; outM = 0.5f; return; }
            std::sort(samples.begin(), samples.end());
            double b = samples[static_cast<size_t>(samples.size() * 0.0001)];
            double wMax = 1.0;
            if (b >= wMax) { b = 0.0; wMax = 1.0; }
            double origMed = samples[samples.size() / 2];
            double med = std::clamp((origMed - b) / (wMax - b), 1e-6, 1.0 - 1e-6);
            double m = std::clamp((med * (T - 1.0)) / (2.0 * med * T - T - med), 1e-6, 1.0 - 1e-6);
            outB = static_cast<float>(b);
            outW = static_cast<float>(wMax);
            outM = static_cast<float>(m);
        };

        if (isGray) {
            float b, wMax, m;
            calcChannelStretch(grayImg->buffer()->data(), b, wMax, m);
            bp.fill(b); wp.fill(wMax); mp.fill(m);
        } else {
            calcChannelStretch(rgbImg->r()->buffer()->data(), bp[0], wp[0], mp[0]);
            calcChannelStretch(rgbImg->g()->buffer()->data(), bp[1], wp[1], mp[1]);
            calcChannelStretch(rgbImg->b()->buffer()->data(), bp[2], wp[2], mp[2]);
        }
    }

    const bool useClahe = (effMode == LocalHist) &&
        ((isGray && static_cast<int>(m_claheGray.size()) == w * h) ||
         (!isGray && static_cast<int>(m_claheR.size()) == w * h &&
          static_cast<int>(m_claheG.size()) == w * h &&
          static_cast<int>(m_claheB.size()) == w * h));

    QImage out(tw, th, QImage::Format_RGB32);
    const double sx = static_cast<double>(w) / tw;
    const double sy = static_cast<double>(h) / th;

    if (isGray) {
        const float* src = useClahe ? m_claheGray.data() : grayImg->buffer()->data();
        const bool cfaActive = isCfaPreviewActive();
        int bayerMap[2][2] = {{0, 1}, {1, 2}};
        if (cfaActive) {
            std::string pat = resolvedCfaPattern();
            if (pat.size() == 4) {
                auto chIdx = [](char c) { return (c == 'R') ? 0 : (c == 'G' ? 1 : 2); };
                bayerMap[0][0] = chIdx(pat[0]);
                bayerMap[0][1] = chIdx(pat[1]);
                bayerMap[1][0] = chIdx(pat[2]);
                bayerMap[1][1] = chIdx(pat[3]);
            }
        }
        for (int ty = 0; ty < th; ++ty) {
            QRgb* scan = reinterpret_cast<QRgb*>(out.scanLine(ty));
            int y = std::clamp(static_cast<int>((ty + 0.5) * sy), 0, h - 1);
            for (int tx = 0; tx < tw; ++tx) {
                int x = std::clamp(static_cast<int>((tx + 0.5) * sx), 0, w - 1);
                if (cfaActive && w >= 2 && h >= 2) {
                    int bx = x & ~1;
                    int by = y & ~1;
                    if (bx + 1 >= w) bx = w - 2;
                    if (by + 1 >= h) by = h - 2;
                    float rgbSum[3] = {0.0f, 0.0f, 0.0f};
                    int rgbCnt[3] = {0, 0, 0};
                    for (int dy = 0; dy < 2; ++dy) {
                        for (int dx = 0; dx < 2; ++dx) {
                            int c = bayerMap[dy][dx];
                            rgbSum[c] += src[(by + dy) * w + (bx + dx)];
                            rgbCnt[c]++;
                        }
                    }
                    float r = rgbCnt[0] ? rgbSum[0] / rgbCnt[0] : 0.0f;
                    float g = rgbCnt[1] ? rgbSum[1] / rgbCnt[1] : 0.0f;
                    float b = rgbCnt[2] ? rgbSum[2] / rgbCnt[2] : 0.0f;
                    if (effMode != Normal && !useClahe) {
                        r = mtfFn(r, bp[0], wp[0], mp[0]);
                        g = mtfFn(g, bp[1], wp[1], mp[1]);
                        b = mtfFn(b, bp[2], wp[2], mp[2]);
                    }
                    int ri = static_cast<int>(std::clamp(r, 0.0f, 1.0f) * 255.0f);
                    int gi = static_cast<int>(std::clamp(g, 0.0f, 1.0f) * 255.0f);
                    int bi = static_cast<int>(std::clamp(b, 0.0f, 1.0f) * 255.0f);
                    if (m_channelMode == RED_ONLY) gi = bi = ri;
                    else if (m_channelMode == GREEN_ONLY) ri = bi = gi;
                    else if (m_channelMode == BLUE_ONLY) ri = gi = bi;
                    scan[tx] = qRgb(ri, gi, bi);
                } else {
                    float v = src[y * w + x];
                    if (effMode != Normal && !useClahe) {
                        v = mtfFn(v, bp[0], wp[0], mp[0]);
                    }
                    int vi = static_cast<int>(std::clamp(std::isfinite(v) ? v : 0.0f, 0.0f, 1.0f) * 255.0f);
                    scan[tx] = qRgb(vi, vi, vi);
                }
            }
        }
    } else {
        const float* srcR = useClahe ? m_claheR.data() : rgbImg->r()->buffer()->data();
        const float* srcG = useClahe ? m_claheG.data() : rgbImg->g()->buffer()->data();
        const float* srcB = useClahe ? m_claheB.data() : rgbImg->b()->buffer()->data();
        for (int ty = 0; ty < th; ++ty) {
            QRgb* scan = reinterpret_cast<QRgb*>(out.scanLine(ty));
            int y = std::clamp(static_cast<int>((ty + 0.5) * sy), 0, h - 1);
            for (int tx = 0; tx < tw; ++tx) {
                int x = std::clamp(static_cast<int>((tx + 0.5) * sx), 0, w - 1);
                size_t idx = static_cast<size_t>(y) * w + x;
                float r = srcR[idx];
                float g = srcG[idx];
                float b = srcB[idx];
                if (effMode != Normal && !useClahe) {
                    r = mtfFn(r, bp[0], wp[0], mp[0]);
                    g = mtfFn(g, bp[1], wp[1], mp[1]);
                    b = mtfFn(b, bp[2], wp[2], mp[2]);
                }
                int ri = static_cast<int>(std::clamp(std::isfinite(r) ? r : 0.0f, 0.0f, 1.0f) * 255.0f);
                int gi = static_cast<int>(std::clamp(std::isfinite(g) ? g : 0.0f, 0.0f, 1.0f) * 255.0f);
                int bi = static_cast<int>(std::clamp(std::isfinite(b) ? b : 0.0f, 0.0f, 1.0f) * 255.0f);
                if (m_channelMode == RED_ONLY) gi = bi = ri;
                else if (m_channelMode == GREEN_ONLY) ri = bi = gi;
                else if (m_channelMode == BLUE_ONLY) ri = gi = bi;
                scan[tx] = qRgb(ri, gi, bi);
            }
        }
    }

    return QPixmap::fromImage(out);
}

void ImageView::drawBackground(QPainter* painter, const QRectF& rect) {
    Q_UNUSED(rect);
    
    int vpW = viewport()->width();
    int vpH = viewport()->height();
    if (vpW <= 0 || vpH <= 0) return;

    if (m_updatesSuspended) {
        if (!m_cachedViewportImage.isNull()) {
            painter->save();
            painter->setTransform(QTransform()); // Reset transform to viewport coordinates
            
            if (m_cachedViewportImage.size() != QSize(vpW, vpH)) {
                painter->drawImage(0, 0, m_cachedViewportImage.scaled(vpW, vpH, Qt::IgnoreAspectRatio, Qt::SmoothTransformation));
            } else {
                painter->drawImage(0, 0, m_cachedViewportImage);
            }
            
            // If the frame is not selected, draw a red X overlay
            if (!m_isFrameSelected) {
                QPen pen(QColor(220, 50, 50, 180), 4);
                painter->setPen(pen);
                painter->drawLine(10, 10, vpW - 10, vpH - 10);
                painter->drawLine(10, vpH - 10, vpW - 10, 10);
            }
            
            painter->restore();
            return;
        } else {
            painter->fillRect(viewport()->rect(), QColor("#1e1e1e"));
            return;
        }
    }

    // 1. Get the image dimensions and buffer pointers
    int imgW = 0, imgH = 0;
    const float* bufGray = nullptr;
    const float* bufR = nullptr;
    const float* bufG = nullptr;
    const float* bufB = nullptr;
    bool isRGB = false;
    bool cfaOnTheFly = false;
    bool cfaMosaicMode = false;
    int grayLutChan = 0;
    int bayerMap[2][2] = {{0, 1}, {1, 2}};

    ImageVariant actImg = activeImage();
    if (std::holds_alternative<GrayscaleImagePtr>(actImg)) {
        auto img = std::get<GrayscaleImagePtr>(actImg);
        if (img && img->buffer()) {
            imgW = img->width();
            imgH = img->height();
            if (isCfaPreviewActive()) {
                fillBayerMap(resolvedCfaPattern(), bayerMap);
                cfaMosaicMode = (m_cfaPreviewMode == CfaMosaic);
                if (m_channelMode == RED_ONLY) grayLutChan = 0;
                else if (m_channelMode == GREEN_ONLY) grayLutChan = 1;
                else if (m_channelMode == BLUE_ONLY) grayLutChan = 2;

                if (m_displayMode == LocalHist) {
                    ensureLocalHistComputed();
                    bufR = m_claheR.data();
                    bufG = m_claheG.data();
                    bufB = m_claheB.data();
                    if (!cfaMosaicMode) {
                        if (m_channelMode == RED_ONLY) {
                            bufGray = bufR;
                            isRGB = false;
                        } else if (m_channelMode == GREEN_ONLY) {
                            bufGray = bufG;
                            isRGB = false;
                        } else if (m_channelMode == BLUE_ONLY) {
                            bufGray = bufB;
                            isRGB = false;
                        } else {
                            isRGB = true;
                        }
                    } else {
                        isRGB = (m_channelMode == RGB_ALL);
                    }
                } else {
                    bufGray = img->buffer()->data();
                    cfaOnTheFly = true;
                    isRGB = (m_channelMode == RGB_ALL);
                }
            } else if (m_displayMode == LocalHist) {
                ensureLocalHistComputed();
                bufGray = m_claheGray.data();
            } else {
                bufGray = img->buffer()->data();
            }
        }
    } else if (std::holds_alternative<RGBImagePtr>(actImg)) {
        auto img = std::get<RGBImagePtr>(actImg);
        if (img && img->r() && img->g() && img->b()) {
            imgW = img->width();
            imgH = img->height();
            
            const float* origR = img->r()->buffer()->data();
            const float* origG = img->g()->buffer()->data();
            const float* origB = img->b()->buffer()->data();

            if (m_displayMode == LocalHist) {
                ensureLocalHistComputed();
                bufR = m_claheR.data();
                bufG = m_claheG.data();
                bufB = m_claheB.data();
            } else {
                bufR = origR;
                bufG = origG;
                bufB = origB;
            }

            // Channel selection redirection
            if (m_channelMode == RED_ONLY) {
                bufGray = bufR;
                grayLutChan = 0;
                isRGB = false;
            } else if (m_channelMode == GREEN_ONLY) {
                bufGray = bufG;
                grayLutChan = 1;
                isRGB = false;
            } else if (m_channelMode == BLUE_ONLY) {
                bufGray = bufB;
                grayLutChan = 2;
                isRGB = false;
            } else {
                isRGB = true;
            }
        }
    }

    if (imgW <= 0 || imgH <= 0) {
        // No image loaded, draw background color
        painter->fillRect(rect, QColor("#1e1e1e"));
        return;
    }

    // 2. Create viewport-sized QImage
    QImage vpImg(vpW, vpH, QImage::Format_RGB32);

    // 3. Precompute transform coefficients from viewport (vx, vy) to scene (sx, sy)
    QPointF p0 = mapToScene(0, 0);
    QPointF p1 = mapToScene(1, 0);
    QPointF p2 = mapToScene(0, 1);
    double dx = p1.x() - p0.x();
    double dy = p2.y() - p0.y();

    // Background color: #1e1e1e (30, 30, 30)
    QRgb bgRgb = qRgb(30, 30, 30);

    // 4. Render loop
    int stepX = std::max(1, static_cast<int>(dx));
    int stepY = std::max(1, static_cast<int>(dy));
    const bool interpolateZoom = Preferences::instance().getInterpolateZoomedPixels();

    // Prepare mask pointers (verified against current image dimensions)
    const float* liveMaskBuf = nullptr;
    bool liveMaskInv = false;
    if (m_maskImage && m_maskEnabled && m_maskImage->buffer() &&
        m_maskImage->width() == imgW && m_maskImage->height() == imgH) {
        liveMaskBuf = m_maskImage->buffer()->data();
        liveMaskInv = m_maskInverted;
    }

    const float* overlayMaskBuf = nullptr;
    bool overlayMaskInv = false;
    if (m_previewMaskImage && m_previewMaskImage->buffer() &&
        m_previewMaskImage->width() == imgW && m_previewMaskImage->height() == imgH) {
        overlayMaskBuf = m_previewMaskImage->buffer()->data();
        overlayMaskInv = false;
    } else if (m_maskImage && m_maskVisible && m_maskImage->buffer() &&
               m_maskImage->width() == imgW && m_maskImage->height() == imgH) {
        overlayMaskBuf = m_maskImage->buffer()->data();
        overlayMaskInv = m_maskInverted;
    }

    #pragma omp parallel for schedule(static)
    for (int vy = 0; vy < vpH; ++vy) {
        QRgb* line = reinterpret_cast<QRgb*>(vpImg.scanLine(vy));
        double sy = p0.y() + vy * dy;
        double sx = p0.x();
        for (int vx = 0; vx < vpW; ++vx, sx += dx) {
            int isx = static_cast<int>(std::floor(sx));
            int isy = static_cast<int>(std::floor(sy));

            if (isx >= 0 && isx < imgW && isy >= 0 && isy < imgH) {
                float r = 0.0f, g = 0.0f, b = 0.0f, val = 0.0f;
                bool pixelRendered = false;

                if (cfaOnTheFly) {
                    if (stepX > 1 || stepY > 1) {
                        int xMax = std::min(imgW, isx + stepX);
                        int yMax = std::min(imgH, isy + stepY);
                        float sumR = 0.0f, sumG = 0.0f, sumB = 0.0f;
                        int cntR = 0, cntG = 0, cntB = 0;
                        for (int py = isy; py < yMax; ++py) {
                            int rOff = py * imgW;
                            const int* rowMap = bayerMap[py & 1];
                            for (int px = isx; px < xMax; ++px) {
                                const float pv = bufGray[rOff + px];
                                const int c = rowMap[px & 1];
                                if (c == 0) { sumR += pv; ++cntR; }
                                else if (c == 1) { sumG += pv; ++cntG; }
                                else { sumB += pv; ++cntB; }
                            }
                        }
                        r = (cntR > 0) ? (sumR / cntR) : 0.0f;
                        g = (cntG > 0) ? (sumG / cntG) : 0.0f;
                        b = (cntB > 0) ? (sumB / cntB) : 0.0f;
                        if (!isRGB) {
                            val = (grayLutChan == 0) ? r : ((grayLutChan == 1) ? g : b);
                        }
                    } else if (cfaMosaicMode) {
                        const int c = bayerMap[isy & 1][isx & 1];
                        const float rawVal = bufGray[isy * imgW + isx];
                        const bool hasPreview = hasLivePreview();
                        float pval = rawVal;
                        if (hasPreview) {
                            int idxLut = qBound(0, static_cast<int>(pval * 65535.0f), 65535);
                            pval = m_livePreviewLut[0][idxLut] / 255.0f;
                            if (liveMaskBuf) {
                                const float wEff = MaskUtils::effectiveWeight(liveMaskBuf[isy * imgW + isx], liveMaskInv);
                                pval = rawVal * (1.0f - wEff) + pval * wEff;
                            }
                        }
                        unsigned char outByte;
                        if (m_displayMode != Normal) {
                            int idxLut = qBound(0, static_cast<int>(pval * 65535.0f), 65535);
                            outByte = m_lut[c][idxLut];
                        } else {
                            outByte = static_cast<unsigned char>(qBound(0.0f, pval * 255.0f, 255.0f));
                        }
                        if (isRGB) {
                            line[vx] = qRgb(c == 0 ? outByte : 0, c == 1 ? outByte : 0, c == 2 ? outByte : 0);
                        } else {
                            unsigned char gOut = (c == grayLutChan) ? outByte : 0;
                            line[vx] = qRgb(gOut, gOut, gOut);
                        }
                        pixelRendered = true;
                    } else if (interpolateZoom && dx < 1.0 && dy < 1.0 && isx + 1 < imgW && isy + 1 < imgH) {
                        float r00, g00, b00, r10, g10, b10, r01, g01, b01, r11, g11, b11;
                        sampleBilinearCFA(bufGray, imgW, imgH, isx,     isy,     bayerMap, r00, g00, b00);
                        sampleBilinearCFA(bufGray, imgW, imgH, isx + 1, isy,     bayerMap, r10, g10, b10);
                        sampleBilinearCFA(bufGray, imgW, imgH, isx,     isy + 1, bayerMap, r01, g01, b01);
                        sampleBilinearCFA(bufGray, imgW, imgH, isx + 1, isy + 1, bayerMap, r11, g11, b11);
                        float fx = static_cast<float>(sx - isx);
                        float fy = static_cast<float>(sy - isy);
                        float w00 = (1.0f - fx) * (1.0f - fy);
                        float w10 = fx * (1.0f - fy);
                        float w01 = (1.0f - fx) * fy;
                        float w11 = fx * fy;
                        r = r00 * w00 + r10 * w10 + r01 * w01 + r11 * w11;
                        g = g00 * w00 + g10 * w10 + g01 * w01 + g11 * w11;
                        b = b00 * w00 + b10 * w10 + b01 * w01 + b11 * w11;
                        if (!isRGB) {
                            val = (grayLutChan == 0) ? r : ((grayLutChan == 1) ? g : b);
                        }
                    } else {
                        sampleBilinearCFA(bufGray, imgW, imgH, isx, isy, bayerMap, r, g, b);
                        if (!isRGB) {
                            val = (grayLutChan == 0) ? r : ((grayLutChan == 1) ? g : b);
                        }
                    }
                } else if (cfaMosaicMode && m_displayMode == LocalHist) {
                    if (stepX > 1 || stepY > 1) {
                        int xMax = std::min(imgW, isx + stepX);
                        int yMax = std::min(imgH, isy + stepY);
                        float sumR = 0.0f, sumG = 0.0f, sumB = 0.0f;
                        int cnt = 0;
                        for (int py = isy; py < yMax; ++py) {
                            int rOff = py * imgW;
                            for (int px = isx; px < xMax; ++px) {
                                int pIdx = rOff + px;
                                sumR += bufR[pIdx];
                                sumG += bufG[pIdx];
                                sumB += bufB[pIdx];
                                ++cnt;
                            }
                        }
                        if (cnt > 0) {
                            r = sumR / cnt;
                            g = sumG / cnt;
                            b = sumB / cnt;
                            if (!isRGB) {
                                val = (grayLutChan == 0) ? r : ((grayLutChan == 1) ? g : b);
                            }
                        }
                    } else {
                        const int c = bayerMap[isy & 1][isx & 1];
                        const int idx = isy * imgW + isx;
                        const float cv = (c == 0) ? bufR[idx] : ((c == 1) ? bufG[idx] : bufB[idx]);
                        const unsigned char outByte = static_cast<unsigned char>(qBound(0.0f, cv * 255.0f, 255.0f));
                        if (isRGB) {
                            line[vx] = qRgb(c == 0 ? outByte : 0, c == 1 ? outByte : 0, c == 2 ? outByte : 0);
                        } else {
                            unsigned char gOut = (c == grayLutChan) ? outByte : 0;
                            line[vx] = qRgb(gOut, gOut, gOut);
                        }
                        pixelRendered = true;
                    }
                } else if (stepX > 1 || stepY > 1) {
                    int xMax = std::min(imgW, isx + stepX);
                    int yMax = std::min(imgH, isy + stepY);
                    float sumR = 0.0f, sumG = 0.0f, sumB = 0.0f, sumV = 0.0f;
                    int cnt = 0;
                    for (int py = isy; py < yMax; ++py) {
                        int rOff = py * imgW;
                        for (int px = isx; px < xMax; ++px) {
                            int pIdx = rOff + px;
                            if (isRGB) {
                                sumR += bufR[pIdx];
                                sumG += bufG[pIdx];
                                sumB += bufB[pIdx];
                            } else {
                                sumV += bufGray[pIdx];
                            }
                            cnt++;
                        }
                    }
                    if (cnt > 0) {
                        if (isRGB) {
                            r = sumR / cnt;
                            g = sumG / cnt;
                            b = sumB / cnt;
                        } else {
                            val = sumV / cnt;
                        }
                    }
                } else if (interpolateZoom && dx < 1.0 && dy < 1.0 && isx + 1 < imgW && isy + 1 < imgH) {
                    int x0 = isx;
                    int y0 = isy;
                    int x1 = x0 + 1;
                    int y1 = y0 + 1;
                    float fx = static_cast<float>(sx - x0);
                    float fy = static_cast<float>(sy - y0);

                    float w00 = (1.0f - fx) * (1.0f - fy);
                    float w10 = fx * (1.0f - fy);
                    float w01 = (1.0f - fx) * fy;
                    float w11 = fx * fy;

                    int i00 = y0 * imgW + x0;
                    int i10 = y0 * imgW + x1;
                    int i01 = y1 * imgW + x0;
                    int i11 = y1 * imgW + x1;

                    if (isRGB) {
                        r = bufR[i00] * w00 + bufR[i10] * w10 + bufR[i01] * w01 + bufR[i11] * w11;
                        g = bufG[i00] * w00 + bufG[i10] * w10 + bufG[i01] * w01 + bufG[i11] * w11;
                        b = bufB[i00] * w00 + bufB[i10] * w10 + bufB[i01] * w01 + bufB[i11] * w11;
                    } else {
                        val = bufGray[i00] * w00 + bufGray[i10] * w10 + bufGray[i01] * w01 + bufGray[i11] * w11;
                    }
                } else {
                    int idx = isy * imgW + isx;
                    if (isRGB) {
                        r = bufR[idx];
                        g = bufG[idx];
                        b = bufB[idx];
                    } else {
                        val = bufGray[idx];
                    }
                }

                if (!pixelRendered && isRGB) {
                    bool hasPreview = hasLivePreview();
                    if (m_displayMode == LocalHist) {
                        int rVal = qBound(0, static_cast<int>(r * 255.0f), 255);
                        int gVal = qBound(0, static_cast<int>(g * 255.0f), 255);
                        int bVal = qBound(0, static_cast<int>(b * 255.0f), 255);
                        line[vx] = qRgb(rVal, gVal, bVal);
                    } else if (m_displayMode != Normal || hasPreview) {
                        float pr = r;
                        float pg = g;
                        float pb = b;

                        if (hasPreview) {
                            int idxR = qBound(0, static_cast<int>(pr * 65535.0f), 65535);
                            int idxG = qBound(0, static_cast<int>(pg * 65535.0f), 65535);
                            int idxB = qBound(0, static_cast<int>(pb * 65535.0f), 65535);
                            pr = m_livePreviewLut[0][idxR] / 255.0f;
                            pg = m_livePreviewLut[1][idxG] / 255.0f;
                            pb = m_livePreviewLut[2][idxB] / 255.0f;

                            if (!m_livePreviewLumLut.empty() || !m_livePreviewSatLut.empty()) {
                                float h_val, s_val, l_val;
                                StretchingAlgorithm::rgbToHsl(pr, pg, pb, h_val, s_val, l_val);
                                if (!m_livePreviewLumLut.empty()) {
                                    int lumIdx = qBound(0, static_cast<int>(l_val * 65535.0f), 65535);
                                    l_val = m_livePreviewLumLut[lumIdx] / 255.0f;
                                }
                                if (!m_livePreviewSatLut.empty()) {
                                    int satIdx = qBound(0, static_cast<int>(s_val * 65535.0f), 65535);
                                    s_val = m_livePreviewSatLut[satIdx] / 255.0f;
                                }
                                StretchingAlgorithm::hslToRgb(h_val, s_val, l_val, pr, pg, pb);
                            }

                            if (liveMaskBuf) {
                                const float wEff = MaskUtils::effectiveWeight(liveMaskBuf[isy * imgW + isx], liveMaskInv);
                                pr = r * (1.0f - wEff) + pr * wEff;
                                pg = g * (1.0f - wEff) + pg * wEff;
                                pb = b * (1.0f - wEff) + pb * wEff;
                            }
                        }

                        unsigned char rOut, gOut, bOut;
                        if (m_displayMode != Normal) {
                            int idxR = qBound(0, static_cast<int>(pr * 65535.0f), 65535);
                            int idxG = qBound(0, static_cast<int>(pg * 65535.0f), 65535);
                            int idxB = qBound(0, static_cast<int>(pb * 65535.0f), 65535);
                            rOut = m_lut[0][idxR];
                            gOut = m_lut[1][idxG];
                            bOut = m_lut[2][idxB];
                        } else {
                            rOut = static_cast<unsigned char>(qBound(0.0f, pr * 255.0f, 255.0f));
                            gOut = static_cast<unsigned char>(qBound(0.0f, pg * 255.0f, 255.0f));
                            bOut = static_cast<unsigned char>(qBound(0.0f, pb * 255.0f, 255.0f));
                        }

                        line[vx] = qRgb(rOut, gOut, bOut);
                    } else {
                        int rVal = qBound(0, static_cast<int>(r * 255.0f), 255);
                        int gVal = qBound(0, static_cast<int>(g * 255.0f), 255);
                        int bVal = qBound(0, static_cast<int>(b * 255.0f), 255);
                        line[vx] = qRgb(rVal, gVal, bVal);
                    }
                } else if (!pixelRendered) {
                    bool hasPreview = hasLivePreview();

                    if (m_displayMode == LocalHist) {
                        int grayVal = qBound(0, static_cast<int>(val * 255.0f), 255);
                        line[vx] = qRgb(grayVal, grayVal, grayVal);
                    } else if (m_displayMode != Normal || hasPreview) {
                        float pval = val;
                        if (hasPreview) {
                            int idxLut = qBound(0, static_cast<int>(pval * 65535.0f), 65535);
                            pval = m_livePreviewLut[0][idxLut] / 255.0f;
                            if (liveMaskBuf) {
                                const float wEff = MaskUtils::effectiveWeight(liveMaskBuf[isy * imgW + isx], liveMaskInv);
                                pval = val * (1.0f - wEff) + pval * wEff;
                            }
                        }

                        unsigned char grayOut;
                        if (m_displayMode != Normal) {
                            int idxLut = qBound(0, static_cast<int>(pval * 65535.0f), 65535);
                            grayOut = m_lut[grayLutChan][idxLut];
                        } else {
                            grayOut = static_cast<unsigned char>(qBound(0.0f, pval * 255.0f, 255.0f));
                        }
                        line[vx] = qRgb(grayOut, grayOut, grayOut);
                    } else {
                        int grayVal = qBound(0, static_cast<int>(val * 255.0f), 255);
                        line[vx] = qRgb(grayVal, grayVal, grayVal);
                    }
                }

                // Rubylith red overlay for protected mask regions (1.0 - effectiveWeight)
                if (overlayMaskBuf) {
                    const float wEff = MaskUtils::effectiveWeight(overlayMaskBuf[isy * imgW + isx], overlayMaskInv);
                    const float alpha = (1.0f - wEff) * 0.45f;
                    if (alpha > 1e-4f) {
                        const QRgb px = line[vx];
                        const float invA = 1.0f - alpha;
                        const int rr = qBound(0, static_cast<int>(qRed(px) * invA + 220.0f * alpha), 255);
                        const int gg = qBound(0, static_cast<int>(qGreen(px) * invA + 40.0f * alpha), 255);
                        const int bb = qBound(0, static_cast<int>(qBlue(px) * invA + 40.0f * alpha), 255);
                        line[vx] = qRgb(rr, gg, bb);
                    }
                }
            } else {
                line[vx] = bgRgb;
            }
        }
    }

    // 5. Draw the viewport image directly on the viewport (identity transform)
    painter->save();
    painter->setTransform(QTransform()); // Reset transform to viewport coordinates
    painter->drawImage(0, 0, vpImg);

    m_cachedViewportImage = vpImg;

    // If the frame is not selected, draw a red X overlay
    if (!m_isFrameSelected) {
        QPen pen(QColor(220, 50, 50, 180), 4); // Semi-transparent red, width 4
        painter->setPen(pen);
        painter->drawLine(10, 10, vpW - 10, vpH - 10);
        painter->drawLine(10, vpH - 10, vpW - 10, 10);
    }

    painter->restore();
}

void ImageView::setFrameSelectedStatus(bool selected) {
    if (m_isFrameSelected != selected) {
        m_isFrameSelected = selected;
        viewport()->update();
    }
}

void ImageView::setShowStars(bool show) {
    if (m_showStars != show) {
        m_showStars = show;
        viewport()->update();
    }
}

void ImageView::setShowConstellations(bool show) {
    if (m_showConstellations != show) {
        m_showConstellations = show;
        viewport()->update();
    }
}

void ImageView::setMaskOverlay(GrayscaleImagePtr mask, bool enabled, bool inverted, bool visible) {
    m_maskImage = std::move(mask);
    m_maskEnabled = enabled;
    m_maskInverted = inverted;
    m_maskVisible = visible;
    viewport()->update();
}

void ImageView::clearMaskOverlay() {
    if (m_maskImage) {
        m_maskImage.reset();
        viewport()->update();
    }
}

void ImageView::setPreviewMaskOverlay(GrayscaleImagePtr mask) {
    m_previewMaskImage = std::move(mask);
    viewport()->update();
}

void ImageView::clearPreviewMaskOverlay() {
    if (m_previewMaskImage) {
        m_previewMaskImage.reset();
        viewport()->update();
    }
}

void ImageView::setStars(const std::vector<Star>& stars) {
    m_stars = stars;
    viewport()->update();
}

void ImageView::setBgeMode(bool enabled) {
    if (m_bgeMode != enabled) {
        m_bgeMode = enabled;
        if (!enabled) {
            m_showBgeControlPoints = false;
        }
        viewport()->update();
    }
}

void ImageView::setShowBgeControlPoints(bool show, bool manual) {
    if (m_showBgeControlPoints != show) {
        m_showBgeControlPoints = show;
        if (manual) {
            m_bgeControlPointsManuallyToggled = true;
        }
        viewport()->update();
        emit bgeControlPointsVisibilityChanged();
    }
}

std::vector<std::pair<double, double>> ImageView::getBgeControlPoints() const {
    // Always read from the base image (m_currentImage), not activeImage().
    // During preview, activeImage() returns m_previewImage which is a freshly
    // computed result with no control points stored on its buffer.
    if (std::holds_alternative<GrayscaleImagePtr>(m_currentImage)) {
        if (auto img = std::get<GrayscaleImagePtr>(m_currentImage)) {
            if (img->buffer()) return img->buffer()->bgeControlPoints();
        }
    } else if (std::holds_alternative<RGBImagePtr>(m_currentImage)) {
        if (auto img = std::get<RGBImagePtr>(m_currentImage)) {
            if (img->r() && img->r()->buffer()) return img->r()->buffer()->bgeControlPoints();
        }
    }
    return {};
}

void ImageView::setBgeControlPoints(const std::vector<std::pair<double, double>>& pts, bool notify) {
    // Always write to the base image (m_currentImage), not activeImage().
    if (std::holds_alternative<GrayscaleImagePtr>(m_currentImage)) {
        if (auto img = std::get<GrayscaleImagePtr>(m_currentImage)) {
            if (img->buffer()) img->buffer()->setBgeControlPoints(pts);
        }
    } else if (std::holds_alternative<RGBImagePtr>(m_currentImage)) {
        if (auto img = std::get<RGBImagePtr>(m_currentImage)) {
            if (img->r() && img->r()->buffer()) img->r()->buffer()->setBgeControlPoints(pts);
            if (img->g() && img->g()->buffer()) img->g()->buffer()->setBgeControlPoints(pts);
            if (img->b() && img->b()->buffer()) img->b()->buffer()->setBgeControlPoints(pts);
        }
    }
    m_bgeControlPointWeights.clear();
    if (pts.empty()) {
        m_showBgeControlPoints = false;
        m_bgeControlPointsManuallyToggled = false;
        emit bgeControlPointsVisibilityChanged();
    }
    if (notify) {
        emit bgeControlPointsChanged();
    }
    viewport()->update();
}

void ImageView::setBgeControlPointWeights(const std::vector<double>& weights) {
    m_bgeControlPointWeights = weights;
    viewport()->update();
}

void ImageView::clearBgeControlPointWeights() {
    if (!m_bgeControlPointWeights.empty()) {
        m_bgeControlPointWeights.clear();
        viewport()->update();
    }
}

double ImageView::bgeControlPointSize() const {
    constexpr double kBgePointScreenSize = 8.0;
    const double scale = transform().m11();
    return (scale > 0.0) ? (kBgePointScreenSize / scale) : kBgePointScreenSize;
}

void ImageView::drawForeground(QPainter* painter, const QRectF& rect) {
    Q_UNUSED(rect);

    // Draw selection overlay
    if (m_hasSelection && !m_selectionRect.isEmpty()) {
        painter->save();
        
        // 1. Draw dashed border (cosmetic pen so it doesn't zoom)
        QPen pen(Qt::blue);
        pen.setWidth(1);
        pen.setCosmetic(true);
        pen.setStyle(Qt::DashLine);
        painter->setPen(pen);
        painter->setBrush(Qt::NoBrush);
        painter->drawRect(m_selectionRect);

        QPen pen2(Qt::white);
        pen2.setWidth(1);
        pen2.setCosmetic(true);
        pen2.setStyle(Qt::DotLine);
        painter->setPen(pen2);
        painter->drawRect(m_selectionRect);

        // 2. Draw dark stencil overlay outside selection
        QSize sz = currentImageSize();
        QRectF imageRect(0, 0, sz.width(), sz.height());
        QPainterPath path;
        path.addRect(imageRect);
        path.addRect(m_selectionRect);
        path.setFillRule(Qt::OddEvenFill);
        painter->setBrush(QColor(0, 0, 0, 100)); // ~40% opacity black
        painter->setPen(Qt::NoPen);
        painter->drawPath(path);

        painter->restore();
    }
    
    // Draw BGE Control Points (color-coded by last fit weight when available:
    // cyan = full weight, amber = IRLS downweighted, red with X = unused / effectively rejected)
    auto bgePts = getBgeControlPoints();
    if (m_showBgeControlPoints && !bgePts.empty()) {
        painter->save();
        const double size = bgeControlPointSize();
        const bool hasWeights = (m_bgeControlPointWeights.size() == bgePts.size());

        QPen cyanPen(QColor("#00ffff"));
        cyanPen.setWidth(1);
        cyanPen.setCosmetic(true);
        QBrush cyanBrush(QColor(0, 255, 255, 40));

        QPen amberPen(QColor("#ffaa00"));
        amberPen.setWidth(1);
        amberPen.setCosmetic(true);
        QBrush amberBrush(QColor(255, 170, 0, 50));

        QPen redPen(QColor("#ff4444"));
        redPen.setWidth(1);
        redPen.setCosmetic(true);
        QBrush redBrush(QColor(255, 68, 68, 55));

        for (size_t i = 0; i < bgePts.size(); ++i) {
            const auto& pt = bgePts[i];
            const double w = hasWeights ? m_bgeControlPointWeights[i] : 1.0;
            QRectF sq(pt.first - size / 2.0, pt.second - size / 2.0, size, size);

            if (w < 0.15) {
                painter->setPen(redPen);
                painter->setBrush(redBrush);
                painter->drawRect(sq);
                painter->drawLine(QPointF(pt.first - size / 3.0, pt.second - size / 3.0),
                                  QPointF(pt.first + size / 3.0, pt.second + size / 3.0));
                painter->drawLine(QPointF(pt.first - size / 3.0, pt.second + size / 3.0),
                                  QPointF(pt.first + size / 3.0, pt.second - size / 3.0));
            } else if (w < 0.85) {
                painter->setPen(amberPen);
                painter->setBrush(amberBrush);
                painter->drawRect(sq);
                painter->drawLine(QPointF(pt.first - size / 4.0, pt.second), QPointF(pt.first + size / 4.0, pt.second));
                painter->drawLine(QPointF(pt.first, pt.second - size / 4.0), QPointF(pt.first, pt.second + size / 4.0));
            } else {
                painter->setPen(cyanPen);
                painter->setBrush(cyanBrush);
                painter->drawRect(sq);
                painter->drawLine(QPointF(pt.first - size / 4.0, pt.second), QPointF(pt.first + size / 4.0, pt.second));
                painter->drawLine(QPointF(pt.first, pt.second - size / 4.0), QPointF(pt.first, pt.second + size / 4.0));
            }
        }
        painter->restore();
    }

    // Draw star circles
    if (m_showStars && !m_stars.empty()) {
        painter->save();
        QPen pen(Qt::green);
        pen.setWidth(1);
        pen.setCosmetic(true); // Keep thickness independent of zoom!
        painter->setPen(pen);
        painter->setBrush(Qt::NoBrush);

        for (const auto& star : m_stars) {
            painter->drawEllipse(QPointF(star.x, star.y), 6.0, 6.0);
            painter->drawLine(QPointF(star.x - 2, star.y), QPointF(star.x + 2, star.y));
            painter->drawLine(QPointF(star.x, star.y - 2), QPointF(star.x, star.y + 2));
        }
        painter->restore();
    }

    // Draw constellation lines
    if (m_showConstellations && !m_stars.empty()) {
        painter->save();
        QPen pen(QColor(0, 191, 255, 120)); // Semi-transparent DeepSkyBlue
        pen.setWidth(1);
        pen.setCosmetic(true);
        painter->setPen(pen);

        int numStars = m_stars.size();
        int kNeighbors = 3;
        for (int i = 0; i < numStars; ++i) {
            std::vector<std::pair<double, int>> dists;
            for (int j = 0; j < numStars; ++j) {
                if (i == j) continue;
                double dx = m_stars[i].x - m_stars[j].x;
                double dy = m_stars[i].y - m_stars[j].y;
                dists.push_back({dx*dx + dy*dy, j});
            }
            std::sort(dists.begin(), dists.end());
            int limit = std::min(kNeighbors, (int)dists.size());
            for (int k = 0; k < limit; ++k) {
                int neighborIdx = dists[k].second;
                if (i < neighborIdx) {
                    painter->drawLine(QPointF(m_stars[i].x, m_stars[i].y), 
                                     QPointF(m_stars[neighborIdx].x, m_stars[neighborIdx].y));
                }
            }
        }
        painter->restore();
    }
}

void ImageView::keyPressEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_Escape) {
        if (m_hasSelection) {
            clearSelection();
            event->accept();
            return;
        }
    }
    if (event->key() == Qt::Key_Left || event->key() == Qt::Key_Right || event->key() == Qt::Key_Space) {
        // Ignore these key events so they bubble up to the parent widget (BatchImageWidget)
        event->ignore();
        return;
    }
    QGraphicsView::keyPressEvent(event);
}

void ImageView::clearSelection() {
    if (m_hasSelection) {
        m_hasSelection = false;
        m_selectionRect = QRect();
        emit selectionChanged();
        viewport()->update();
    }
}

QSize ImageView::currentImageSize() const {
    ImageVariant actImg = activeImage();
    if (std::holds_alternative<GrayscaleImagePtr>(actImg)) {
        auto img = std::get<GrayscaleImagePtr>(actImg);
        if (img) return QSize(img->width(), img->height());
    } else if (std::holds_alternative<RGBImagePtr>(actImg)) {
        auto img = std::get<RGBImagePtr>(actImg);
        if (img) return QSize(img->width(), img->height());
    }
    return QSize(0, 0);
}

ImageView::ResizeHandle ImageView::getResizeHandleAt(const QPointF& scenePos) const {
    if (!m_hasSelection || m_selectionRect.isEmpty()) return HandleNone;

    double tol = 8.0 / transform().m11(); // 8 screen pixels tolerance

    double x = scenePos.x();
    double y = scenePos.y();

    double left = m_selectionRect.left();
    double right = m_selectionRect.right();
    double top = m_selectionRect.top();
    double bottom = m_selectionRect.bottom();

    // Check corners first
    bool nearLeft = std::abs(x - left) <= tol;
    bool nearRight = std::abs(x - right) <= tol;
    bool nearTop = std::abs(y - top) <= tol;
    bool nearBottom = std::abs(y - bottom) <= tol;

    if (nearLeft && nearTop) return HandleTopLeft;
    if (nearRight && nearTop) return HandleTopRight;
    if (nearLeft && nearBottom) return HandleBottomLeft;
    if (nearRight && nearBottom) return HandleBottomRight;

    // Check edges next
    bool withinX = x >= (left - tol) && x <= (right + tol);
    bool withinY = y >= (top - tol) && y <= (bottom + tol);

    if (nearLeft && withinY) return HandleLeft;
    if (nearRight && withinY) return HandleRight;
    if (nearTop && withinX) return HandleTop;
    if (nearBottom && withinX) return HandleBottom;

    return HandleNone;
}

void ImageView::updateResizeCursor(ResizeHandle handle) {
    switch (handle) {
        case HandleTopLeft:
        case HandleBottomRight:
            setCursor(Qt::SizeFDiagCursor);
            break;
        case HandleTopRight:
        case HandleBottomLeft:
            setCursor(Qt::SizeBDiagCursor);
            break;
        case HandleLeft:
        case HandleRight:
            setCursor(Qt::SizeHorCursor);
            break;
        case HandleTop:
        case HandleBottom:
            setCursor(Qt::SizeVerCursor);
            break;
        default:
            setCursor(Qt::ArrowCursor);
            break;
    }
}

} // namespace blastro
