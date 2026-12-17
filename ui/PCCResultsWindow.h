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

#include "algorithms/ColorCalibrationAlgorithm.h"
#include <QWidget>
#include <QPainter>
#include <QLabel>
#include <vector>
#include <string>

namespace blastro {

// ─────────────────────────────────────────────────────────────────────────────
// Internal scatter-plot widget
// ─────────────────────────────────────────────────────────────────────────────
class PCCScatterPlot : public QWidget {
    Q_OBJECT
public:
    enum class Channel { RG, BG };

    explicit PCCScatterPlot(Channel ch, QWidget* parent = nullptr);
    ~PCCScatterPlot() override = default;

    void setData(const std::vector<PCCStarMatch>& matches);

protected:
    void paintEvent(QPaintEvent*) override;

private:
    Channel m_channel;
    std::vector<double> m_obsVals;   // observed ratio (x-axis)
    std::vector<double> m_catVals;   // catalog ratio  (y-axis)
    double m_xMin = 0.0, m_xMax = 1.0;
    double m_yMin = 0.0, m_yMax = 1.0;
    double m_slope = 1.0;

    QPointF toPixel(double x, double y, const QRectF& plotArea) const;
    void computeRobustRange(const std::vector<double>& v, double& lo, double& hi) const;
};

// ─────────────────────────────────────────────────────────────────────────────
// SPCC System Spectral Response Curve Plot (R, G, B effective QE * Filter)
// ─────────────────────────────────────────────────────────────────────────────
class SPCCResponsePlot : public QWidget {
    Q_OBJECT
public:
    explicit SPCCResponsePlot(QWidget* parent = nullptr);
    ~SPCCResponsePlot() override = default;

    void setCurves(const std::vector<double>& wavelengthsNm,
                   const std::vector<double>& respR,
                   const std::vector<double>& respG,
                   const std::vector<double>& respB,
                   const std::string& subtitle = "");

protected:
    void paintEvent(QPaintEvent*) override;

private:
    std::vector<double> m_wl;
    std::vector<double> m_r;
    std::vector<double> m_g;
    std::vector<double> m_b;
    std::string m_subtitle;
};

// ─────────────────────────────────────────────────────────────────────────────
// Top-level results MDI widget
// ─────────────────────────────────────────────────────────────────────────────
class PCCResultsWindow : public QWidget {
    Q_OBJECT
public:
    explicit PCCResultsWindow(QWidget* parent = nullptr);
    ~PCCResultsWindow() override = default;

    // Populate the window with calibration results
    void setResults(const std::vector<PCCStarMatch>& matches,
                    double rShift, double gShift, double bShift,
                    double rScale, double gScale, double bScale,
                    const std::string& catalogName,
                    const std::string& targetImageName,
                    bool isSpectral = false,
                    const SpccDiagnostics* spccDiag = nullptr);

private:
    QLabel* m_headerLabel;
    PCCScatterPlot* m_rgPlot;
    PCCScatterPlot* m_bgPlot;
    SPCCResponsePlot* m_responsePlot;
    QLabel*         m_statsLabel;
};

} // namespace blastro
