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

#include "PCCResultsWindow.h"
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QGridLayout>
#include <QFrame>
#include <QPainter>
#include <QPainterPath>
#include <QFont>
#include <QFontMetrics>
#include <cmath>
#include <algorithm>
#include <numeric>

namespace blastro {

// ─────────────────────────────────────────────────────────────────────────────
// PCCScatterPlot
// ─────────────────────────────────────────────────────────────────────────────

PCCScatterPlot::PCCScatterPlot(Channel ch, QWidget* parent)
    : QWidget(parent), m_channel(ch)
{
    setMinimumSize(220, 220);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    setStyleSheet("background-color: #1a1a2e;");
}

void PCCScatterPlot::setData(const std::vector<PCCStarMatch>& matches) {
    m_obsVals.clear();
    m_catVals.clear();

    for (const auto& m : matches) {
        if (m_channel == Channel::RG) {
            m_obsVals.push_back(m.obsRG);
            m_catVals.push_back(m.catRG);
        } else {
            m_obsVals.push_back(m.obsBG);
            m_catVals.push_back(m.catBG);
        }
    }

    if (!m_obsVals.empty()) {
        computeRobustRange(m_obsVals, m_xMin, m_xMax);
        computeRobustRange(m_catVals, m_yMin, m_yMax);

        // Fit a line through origin: slope = sum(obs*cat) / sum(obs*obs)
        double sumXY = 0.0, sumXX = 0.0;
        for (size_t i = 0; i < m_obsVals.size(); ++i) {
            sumXY += m_obsVals[i] * m_catVals[i];
            sumXX += m_obsVals[i] * m_obsVals[i];
        }
        m_slope = (sumXX > 1e-12) ? (sumXY / sumXX) : 1.0;
    }

    update();
}

void PCCScatterPlot::computeRobustRange(const std::vector<double>& v, double& lo, double& hi) const {
    if (v.empty()) { lo = 0.0; hi = 1.0; return; }
    std::vector<double> sorted(v);
    std::sort(sorted.begin(), sorted.end());
    size_t n = sorted.size();
    // Use 2nd–98th percentile range with 10% padding
    lo = sorted[std::max<size_t>(0, n / 50)];
    hi = sorted[std::min<size_t>(n - 1, n - 1 - n / 50)];
    double pad = (hi - lo) * 0.12;
    if (pad < 1e-6) pad = 0.05 * std::max(1.0, hi);
    lo -= pad;
    hi += pad;
    if (lo < 0.0) lo = 0.0;
}

QPointF PCCScatterPlot::toPixel(double x, double y, const QRectF& r) const {
    double px = r.left() + (x - m_xMin) / (m_xMax - m_xMin) * r.width();
    double py = r.bottom() - (y - m_yMin) / (m_yMax - m_yMin) * r.height();
    return QPointF(px, py);
}

void PCCScatterPlot::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);

    QColor bgColor(26, 26, 46);
    QColor gridColor(50, 55, 80);
    QColor axisColor(120, 130, 160);
    QColor dotColor  = (m_channel == Channel::RG) ? QColor(230, 90, 80) : QColor(80, 150, 230);
    QColor fitColor  = QColor(255, 210, 80);
    QColor labelColor(190, 200, 220);

    // Background
    p.fillRect(rect(), bgColor);

    // Margins for axes
    const int mL = 56, mR = 12, mT = 28, mB = 44;
    QRectF plotArea(mL, mT, width() - mL - mR, height() - mT - mB);
    if (plotArea.width() < 10 || plotArea.height() < 10) return;

    // Draw plot area background
    p.fillRect(plotArea, QColor(20, 20, 38));
    p.setPen(QPen(gridColor, 0.5));
    p.drawRect(plotArea);

    // Grid lines (5 divisions each axis)
    p.setPen(QPen(gridColor, 0.5, Qt::DashLine));
    int nGrid = 5;
    for (int i = 1; i < nGrid; ++i) {
        double fx = m_xMin + i * (m_xMax - m_xMin) / nGrid;
        double fy = m_yMin + i * (m_yMax - m_yMin) / nGrid;
        QPointF gx0 = toPixel(fx, m_yMin, plotArea);
        QPointF gx1 = toPixel(fx, m_yMax, plotArea);
        QPointF gy0 = toPixel(m_xMin, fy, plotArea);
        QPointF gy1 = toPixel(m_xMax, fy, plotArea);
        p.drawLine(gx0, gx1);
        p.drawLine(gy0, gy1);
    }

    if (!m_obsVals.empty()) {
        // Best-fit line through origin: y = slope * x
        double fitX0 = m_xMin;
        double fitX1 = m_xMax;
        double fitY0 = m_slope * fitX0;
        double fitY1 = m_slope * fitX1;
        // Clip to plot range
        fitY0 = std::clamp(fitY0, m_yMin, m_yMax);
        fitY1 = std::clamp(fitY1, m_yMin, m_yMax);
        p.setPen(QPen(fitColor, 1.5));
        p.drawLine(toPixel(fitX0, fitY0, plotArea), toPixel(fitX1, fitY1, plotArea));

        // Data points
        p.setPen(Qt::NoPen);
        p.setBrush(QBrush(dotColor));
        const double dotR = std::clamp(plotArea.width() / 60.0, 2.0, 5.0);
        for (size_t i = 0; i < m_obsVals.size(); ++i) {
            QPointF pt = toPixel(m_obsVals[i], m_catVals[i], plotArea);
            if (plotArea.contains(pt)) {
                p.drawEllipse(pt, dotR, dotR);
            }
        }
    }

    // Axis labels and tick values
    QFont font = p.font();
    font.setPointSizeF(std::max(7.0, std::min(9.0, width() / 40.0)));
    p.setFont(font);
    QFontMetrics fm(font);
    p.setPen(axisColor);

    const char* xLabel = (m_channel == Channel::RG) ? "Observed  R/G" : "Observed  B/G";
    const char* yLabel = (m_channel == Channel::RG) ? "Model  R/G  (color-corrected)"  : "Model  B/G  (color-corrected)";
    const char* title  = (m_channel == Channel::RG) ? "R/G  Color  Ratio" : "B/G  Color  Ratio";

    // X-axis label
    p.drawText(QRect(mL, height() - mB + 24, width() - mL - mR, 18),
               Qt::AlignHCenter, QString(xLabel));

    // Y-axis label (rotated)
    p.save();
    p.translate(0, height() / 2.0);
    p.rotate(-90);
    p.drawText(QRect(-height() / 2, 0, height(), 18), Qt::AlignHCenter, QString(yLabel));
    p.restore();

    // Title
    QFont titleFont = font;
    titleFont.setBold(true);
    p.setFont(titleFont);
    p.setPen(labelColor);
    p.drawText(QRect(mL, 4, width() - mL - mR, mT - 4), Qt::AlignHCenter | Qt::AlignVCenter, QString(title));
    p.setFont(font);

    // Tick values
    p.setPen(axisColor);
    auto fmt3 = [](double v) { return QString::number(v, 'f', 3); };
    // X ticks (bottom, 3 ticks)
    for (int i = 0; i <= 3; ++i) {
        double v = m_xMin + i * (m_xMax - m_xMin) / 3.0;
        QPointF pt = toPixel(v, m_yMin, plotArea);
        p.drawLine(QPointF(pt.x(), plotArea.bottom()), QPointF(pt.x(), plotArea.bottom() + 4));
        QString lbl = fmt3(v);
        int tw = fm.horizontalAdvance(lbl);
        p.drawText(QRectF(pt.x() - tw / 2.0, plotArea.bottom() + 5, tw + 4, 14), lbl);
    }
    // Y ticks (left, 3 ticks)
    for (int i = 0; i <= 3; ++i) {
        double v = m_yMin + i * (m_yMax - m_yMin) / 3.0;
        QPointF pt = toPixel(m_xMin, v, plotArea);
        p.drawLine(QPointF(plotArea.left() - 4, pt.y()), QPointF(plotArea.left(), pt.y()));
        QString lbl = fmt3(v);
        int tw = fm.horizontalAdvance(lbl);
        p.drawText(QRectF(plotArea.left() - tw - 6, pt.y() - 7, tw + 4, 14), lbl);
    }

    // Star count + slope annotation
    if (!m_obsVals.empty()) {
        QFont smallFont = font;
        smallFont.setPointSizeF(font.pointSizeF() - 1);
        p.setFont(smallFont);
        p.setPen(QColor(160, 170, 190));
        p.drawText(QRect(mL + 4, mT + 4, 160, 14),
                   QString("n = %1   slope = %2").arg(m_obsVals.size()).arg(m_slope, 0, 'f', 4));
    }
}

// ─────────────────────────────────────────────────────────────────────────────
// SPCCResponsePlot
// ─────────────────────────────────────────────────────────────────────────────

SPCCResponsePlot::SPCCResponsePlot(QWidget* parent)
    : QWidget(parent)
{
    setMinimumHeight(130);
    setMaximumHeight(165);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setStyleSheet("background-color: #1a1a2e;");
}

void SPCCResponsePlot::setCurves(const std::vector<double>& wavelengthsNm,
                                 const std::vector<double>& respR,
                                 const std::vector<double>& respG,
                                 const std::vector<double>& respB,
                                 const std::string& subtitle) {
    m_wl = wavelengthsNm;
    m_r  = respR;
    m_g  = respG;
    m_b  = respB;
    m_subtitle = subtitle;
    update();
}

void SPCCResponsePlot::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);

    p.fillRect(rect(), QColor(26, 26, 46));

    const int mL = 48, mR = 14, mT = 24, mB = 28;
    QRectF area(mL, mT, width() - mL - mR, height() - mT - mB);
    if (area.width() < 20 || area.height() < 20 || m_wl.size() < 2) return;

    p.fillRect(area, QColor(20, 20, 38));
    p.setPen(QPen(QColor(50, 55, 80), 0.5));
    p.drawRect(area);

    double xMin = 350.0, xMax = 1000.0;
    double yMax = 0.01;
    for (size_t i = 0; i < m_wl.size(); ++i) {
        if (i < m_r.size()) yMax = std::max(yMax, m_r[i]);
        if (i < m_g.size()) yMax = std::max(yMax, m_g[i]);
        if (i < m_b.size()) yMax = std::max(yMax, m_b[i]);
    }
    yMax *= 1.08;

    auto toPt = [&](double lam, double val) {
        double px = area.left() + (lam - xMin) / (xMax - xMin) * area.width();
        double py = area.bottom() - std::clamp(val / yMax, 0.0, 1.0) * area.height();
        return QPointF(px, py);
    };

    // Vertical wavelength grid lines (400..900 nm)
    QFont font = p.font();
    font.setPointSizeF(8.0);
    p.setFont(font);
    QFontMetrics fm(font);
    for (int wl = 400; wl <= 900; wl += 100) {
        QPointF p0 = toPt(wl, 0.0);
        QPointF p1 = toPt(wl, yMax);
        p.setPen(QPen(QColor(50, 55, 80), 0.5, Qt::DashLine));
        p.drawLine(p0, p1);
        p.setPen(QColor(140, 150, 180));
        QString lbl = QString::number(wl) + "nm";
        int tw = fm.horizontalAdvance(lbl);
        p.drawText(QRectF(p0.x() - tw / 2.0, area.bottom() + 4, tw + 4, 14), lbl);
    }

    auto drawCurve = [&](const std::vector<double>& vals, const QColor& col) {
        if (vals.size() != m_wl.size()) return;
        QPainterPath path;
        bool started = false;
        for (size_t i = 0; i < m_wl.size(); ++i) {
            if (m_wl[i] < xMin || m_wl[i] > xMax) continue;
            QPointF pt = toPt(m_wl[i], vals[i]);
            if (!started) {
                path.moveTo(pt);
                started = true;
            } else {
                path.lineTo(pt);
            }
        }
        p.setPen(QPen(col, 1.8));
        p.setBrush(Qt::NoBrush);
        p.drawPath(path);
    };

    drawCurve(m_r, QColor(235, 85, 80));
    drawCurve(m_g, QColor(80, 210, 110));
    drawCurve(m_b, QColor(80, 155, 240));

    // Title
    QFont titleFont = font;
    titleFont.setBold(true);
    p.setFont(titleFont);
    p.setPen(QColor(190, 200, 220));
    QString title = "System Spectral Response  QE(\u03BB) \u00D7 Filter(\u03BB)";
    if (!m_subtitle.empty()) {
        title += "  \u2014  " + QString::fromStdString(m_subtitle);
    }
    p.drawText(QRect(mL, 3, width() - mL - mR, mT - 3), Qt::AlignLeft | Qt::AlignVCenter, title);

    // Y peak label
    p.setFont(font);
    p.setPen(QColor(140, 150, 180));
    p.drawText(QRect(4, mT - 4, mL - 8, 14), Qt::AlignRight, QString::number(yMax / 1.08, 'f', 2));
    p.drawText(QRect(4, static_cast<int>(area.bottom()) - 10, mL - 8, 14), Qt::AlignRight, "0.00");
}

// ─────────────────────────────────────────────────────────────────────────────
// PCCResultsWindow
// ─────────────────────────────────────────────────────────────────────────────

PCCResultsWindow::PCCResultsWindow(QWidget* parent)
    : QWidget(parent)
{
    setWindowTitle("Color Calibration Results");

    // Dark theme background
    setStyleSheet(
        "PCCResultsWindow { background-color: #12121f; }"
        "QLabel#header { color: #b0c4e0; font-size: 11pt; font-weight: bold; padding: 4px 0px; }"
        "QLabel#stats  { color: #c8d8f0; font-size: 9pt; font-family: monospace; "
        "                background-color: #1a1a2e; border: 1px solid #2a3050; "
        "                border-radius: 4px; padding: 8px; }"
        "QFrame#divider { background-color: #2a3050; }"
    );

    QVBoxLayout* root = new QVBoxLayout(this);
    root->setContentsMargins(10, 10, 10, 10);
    root->setSpacing(8);

    // Header
    m_headerLabel = new QLabel("Color Calibration Results", this);
    m_headerLabel->setObjectName("header");
    m_headerLabel->setAlignment(Qt::AlignHCenter);
    root->addWidget(m_headerLabel);

    // Thin divider
    QFrame* div = new QFrame(this);
    div->setObjectName("divider");
    div->setFrameShape(QFrame::HLine);
    div->setFixedHeight(1);
    root->addWidget(div);

    // Scatter plots (side by side)
    QHBoxLayout* plotRow = new QHBoxLayout();
    plotRow->setSpacing(6);
    m_rgPlot = new PCCScatterPlot(PCCScatterPlot::Channel::RG, this);
    m_bgPlot = new PCCScatterPlot(PCCScatterPlot::Channel::BG, this);
    plotRow->addWidget(m_rgPlot, 1);
    plotRow->addWidget(m_bgPlot, 1);
    root->addLayout(plotRow, 1);

    // Optional SPCC spectral response plot (hidden for PCC)
    m_responsePlot = new SPCCResponsePlot(this);
    m_responsePlot->setVisible(false);
    root->addWidget(m_responsePlot, 0);

    // Statistics panel
    m_statsLabel = new QLabel("No results yet.", this);
    m_statsLabel->setObjectName("stats");
    m_statsLabel->setWordWrap(true);
    m_statsLabel->setAlignment(Qt::AlignLeft | Qt::AlignTop);
    m_statsLabel->setMinimumHeight(110);
    root->addWidget(m_statsLabel, 0);

    resize(740, 620);
}

void PCCResultsWindow::setResults(const std::vector<PCCStarMatch>& matches,
                                   double rShift, double gShift, double bShift,
                                   double rScale, double gScale, double bScale,
                                   const std::string& catalogName,
                                   const std::string& targetImageName,
                                   bool isSpectral,
                                   const SpccDiagnostics* spccDiag) {
    if (m_headerLabel) {
        m_headerLabel->setText(isSpectral ? "Spectrophotometric Color Calibration (SPCC) Results"
                                          : "Photometric Color Calibration (PCC) Results");
    }
    setWindowTitle(isSpectral ? "SPCC Results" : "PCC Results");

    m_rgPlot->setData(matches);
    m_bgPlot->setData(matches);

    if (m_responsePlot) {
        if (isSpectral && spccDiag && !spccDiag->wavelengthsNm.empty()) {
            std::string sub = spccDiag->resolvedSensor + " | " + spccDiag->resolvedFilterSummary;
            m_responsePlot->setCurves(spccDiag->wavelengthsNm,
                                      spccDiag->responseR,
                                      spccDiag->responseG,
                                      spccDiag->responseB,
                                      sub);
            m_responsePlot->setVisible(true);
        } else {
            m_responsePlot->setVisible(false);
        }
    }

    // Build statistics text
    int n = static_cast<int>(matches.size());

    double sumSqRG  = 0.0, sumSqBG  = 0.0;
    double sumObs2RG = 0.0, sumObsCatRG = 0.0;
    double sumObs2BG = 0.0, sumObsCatBG = 0.0;
    for (const auto& m : matches) {
        double dRG = m.obsRG - m.catRG;
        double dBG = m.obsBG - m.catBG;
        sumSqRG  += dRG * dRG;
        sumSqBG  += dBG * dBG;
        sumObs2RG   += m.obsRG * m.obsRG;
        sumObsCatRG += m.obsRG * m.catRG;
        sumObs2BG   += m.obsBG * m.obsBG;
        sumObsCatBG += m.obsBG * m.catBG;
    }
    double rmseRG  = n > 0 ? std::sqrt(sumSqRG / n) : 0.0;
    double rmseBG  = n > 0 ? std::sqrt(sumSqBG / n) : 0.0;
    double slopeRG = (sumObs2RG > 1e-12) ? (sumObsCatRG / sumObs2RG) : 1.0;
    double slopeBG = (sumObs2BG > 1e-12) ? (sumObsCatBG / sumObs2BG) : 1.0;

    QString cat    = QString::fromStdString(catalogName);
    QString target = QString::fromStdString(targetImageName);

    QString filterNote;
    if (isSpectral) {
        if (spccDiag) {
            QString modeStr = (spccDiag->resolvedMode == "osc") ? "OSC" : "Mono";
            filterNote = QString(
                "Method: SPCC (%1) \u2014 Photon-Flux Integration (336\u20131020 nm, 2.5\u03C3 SNR-weighted fit)\n"
                "Equipment:  Sensor = %2\n"
                "            Filter = %3\n"
                "            White Ref = %4\n"
                "Spectra:    %5   |   Survivors (R/B): %6 / %7\n"
                "Data Credit: Siril FOSS datasets (https://siril.org, GPLv3) & ESA Gaia DR3 open data."
            )
            .arg(modeStr)
            .arg(QString::fromStdString(spccDiag->resolvedSensor))
            .arg(QString::fromStdString(spccDiag->resolvedFilterSummary))
            .arg(QString::fromStdString(spccDiag->resolvedWhiteRef))
            .arg(spccDiag->usedGaiaXpSpectra ? "Gaia DR3 XP 343-pt spectra" : "Planck blackbody fallback")
            .arg(spccDiag->activeStarsR)
            .arg(spccDiag->activeStarsB);
        } else {
            filterNote = "Method: Spectrophotometric Color Calibration (SPCC)\n"
                         "Data Credit: Siril FOSS datasets (https://siril.org, GPLv3) & ESA Gaia DR3 open data.";
        }
    } else {
        bool isGaia = (catalogName.find("Gaia") != std::string::npos ||
                       catalogName.find("gaia") != std::string::npos);
        filterNote = isGaia
            ? "Method: Photometric Calibration (Gaia DR3 G/BP/RP)\n"
              "Data Credit: Siril Gaia DR3 HEALPix catalogs (https://siril.org, GPLv3) & ESA Gaia DR3."
            : "Method: Photometric Calibration (APASS DR9 Johnson B/V/r')\n"
              "APASS uses Johnson/Sloan passbands. Residual scatter reflects stellar color diversity\n"
              "and sensor QE differences.";
    }

    QString stats = QString(
        "Image:      %1\n"
        "Catalog:    %2    Matched Stars: %3\n"
        "\n"
        "Background Offsets (sky):   R = %4    G = %5    B = %6\n"
        "Color Scale Gains:          R = %7    G = %8    B = %9\n"
        "\n"
        "Color Transform (model/observed ratio):\n"
        "   R/G slope = %10       B/G slope = %11\n"
        "\n"
        "Fit Residuals (obs \u2212 model): R/G RMS = %12    B/G RMS = %13\n"
        "\n"
        "%14"
    )
    .arg(target.isEmpty() ? "(unknown)" : target)
    .arg(cat.isEmpty() ? "(unknown)" : cat)
    .arg(n)
    .arg(rShift, 0, 'f', 5)
    .arg(gShift, 0, 'f', 5)
    .arg(bShift, 0, 'f', 5)
    .arg(rScale, 0, 'f', 5)
    .arg(gScale, 0, 'f', 5)
    .arg(bScale, 0, 'f', 5)
    .arg(slopeRG, 0, 'f', 4)
    .arg(slopeBG, 0, 'f', 4)
    .arg(rmseRG, 0, 'f', 5)
    .arg(rmseBG, 0, 'f', 5)
    .arg(filterNote);

    m_statsLabel->setText(stats);
}

} // namespace blastro
