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

#include "ui/ToolbarIconHelper.h"
#include <QFileInfo>
#include <QFont>
#include <QFontMetrics>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <cmath>

namespace blastro {

namespace {

const QColor kStroke(226, 232, 238);
const QColor kMuted(145, 155, 165);
const QColor kAccent(0, 188, 212);    // BLastro cyan
const QColor kAccent2(0, 122, 204);   // BLastro blue
const QColor kRed(230, 85, 85);
const QColor kGreen(80, 200, 120);
const QColor kBlue(90, 160, 245);
const QColor kGold(240, 195, 75);

void drawBuiltinVector(QPainter& p, const QString& id, int s) {
    // Coordinate space normalized to 0..24
    p.save();
    p.scale(s / 24.0, s / 24.0);
    p.setRenderHint(QPainter::Antialiasing, true);

    QPen strokePen(kStroke, 1.7, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    QPen accentPen(kAccent, 1.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    QPen mutedPen(kMuted, 1.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);

    if (id == "open_image") {
        p.setPen(strokePen);
        p.drawRoundedRect(QRectF(3, 5, 18, 14), 2, 2);
        p.setPen(accentPen);
        p.setBrush(kAccent);
        p.drawEllipse(QPointF(8.5, 9.5), 1.6, 1.6);
        p.setBrush(Qt::NoBrush);
        p.setPen(strokePen);
        QPainterPath m;
        m.moveTo(4, 17); m.lineTo(9.5, 12); m.lineTo(13.5, 15.5); m.lineTo(16.5, 12.5); m.lineTo(20, 17);
        p.drawPath(m);
    } else if (id == "open_batch") {
        p.setPen(mutedPen);
        p.drawRoundedRect(QRectF(6, 3.5, 15, 11.5), 2, 2);
        p.setPen(strokePen);
        p.setBrush(QColor(28, 28, 30));
        p.drawRoundedRect(QRectF(3, 7, 15, 12.5), 2, 2);
        p.setBrush(Qt::NoBrush);
        p.setPen(accentPen);
        p.drawEllipse(QPointF(7.5, 11), 1.3, 1.3);
        p.setPen(strokePen);
        QPainterPath m;
        m.moveTo(4, 18); m.lineTo(9, 13.5); m.lineTo(12.5, 16.5); m.lineTo(17, 13);
        p.drawPath(m);
    } else if (id == "save_image") {
        p.setPen(strokePen);
        QPainterPath body;
        body.moveTo(4, 4); body.lineTo(17, 4); body.lineTo(20, 7); body.lineTo(20, 20);
        body.lineTo(4, 20); body.closeSubpath();
        p.drawPath(body);
        p.drawRect(QRectF(7.5, 4, 7.5, 5.5));
        p.setPen(accentPen);
        p.drawRect(QRectF(7, 13, 10, 7));
    } else if (id == "export_image") {
        p.setPen(strokePen);
        p.drawRoundedRect(QRectF(3.5, 6, 13, 14), 2, 2);
        p.setPen(accentPen);
        p.drawLine(QPointF(11, 13), QPointF(20.5, 4.5));
        p.drawLine(QPointF(15, 4.5), QPointF(20.5, 4.5));
        p.drawLine(QPointF(20.5, 4.5), QPointF(20.5, 10));
    } else if (id == "open_project") {
        p.setPen(strokePen);
        QPainterPath f;
        f.moveTo(3, 6); f.lineTo(9.5, 6); f.lineTo(11.5, 8.5); f.lineTo(21, 8.5);
        f.lineTo(21, 19); f.lineTo(3, 19); f.closeSubpath();
        p.drawPath(f);
        p.setPen(accentPen);
        p.drawLine(QPointF(6.5, 13.5), QPointF(17.5, 13.5));
    } else if (id == "save_project") {
        p.setPen(strokePen);
        QPainterPath f;
        f.moveTo(3, 6); f.lineTo(9.5, 6); f.lineTo(11.5, 8.5); f.lineTo(21, 8.5);
        f.lineTo(21, 19); f.lineTo(3, 19); f.closeSubpath();
        p.drawPath(f);
        p.setPen(accentPen);
        p.drawLine(QPointF(12, 11), QPointF(12, 16.5));
        p.drawLine(QPointF(9.5, 14), QPointF(12, 16.8));
        p.drawLine(QPointF(14.5, 14), QPointF(12, 16.8));
    } else if (id == "undo") {
        p.setPen(strokePen);
        QPainterPath arc;
        arc.moveTo(5, 9.5); arc.lineTo(14.5, 9.5);
        arc.arcTo(QRectF(10, 9.5, 9, 9), 90, -180);
        arc.lineTo(8, 18.5);
        p.drawPath(arc);
        p.setPen(accentPen);
        p.drawLine(QPointF(8.5, 6), QPointF(4.8, 9.5));
        p.drawLine(QPointF(8.5, 13), QPointF(4.8, 9.5));
    } else if (id == "redo") {
        p.setPen(strokePen);
        QPainterPath arc;
        arc.moveTo(19, 9.5); arc.lineTo(9.5, 9.5);
        arc.arcTo(QRectF(5, 9.5, 9, 9), 90, 180);
        arc.lineTo(16, 18.5);
        p.drawPath(arc);
        p.setPen(accentPen);
        p.drawLine(QPointF(15.5, 6), QPointF(19.2, 9.5));
        p.drawLine(QPointF(15.5, 13), QPointF(19.2, 9.5));
    } else if (id == "history") {
        p.setPen(strokePen);
        p.drawEllipse(QPointF(12, 12), 8.2, 8.2);
        p.setPen(accentPen);
        p.drawLine(QPointF(12, 7.5), QPointF(12, 12));
        p.drawLine(QPointF(12, 12), QPointF(15.8, 14.2));
    } else if (id == "clone") {
        p.setPen(mutedPen);
        p.drawRoundedRect(QRectF(4, 4, 11, 11), 2, 2);
        p.setPen(accentPen);
        p.setBrush(QColor(28, 28, 30));
        p.drawRoundedRect(QRectF(9, 9, 11, 11), 2, 2);
    } else if (id == "crop") {
        p.setPen(strokePen);
        p.drawLine(QPointF(7, 3), QPointF(7, 17));
        p.drawLine(QPointF(7, 17), QPointF(21, 17));
        p.setPen(accentPen);
        p.drawLine(QPointF(3, 7), QPointF(17, 7));
        p.drawLine(QPointF(17, 7), QPointF(17, 21));
    } else if (id == "mask") {
        p.setPen(strokePen);
        p.drawRoundedRect(QRectF(3.5, 4.5, 17, 15), 2.5, 2.5);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(220, 65, 65, 180));
        p.drawEllipse(QPointF(12, 12), 4.5, 4.5);
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(kRed, 1.5));
        p.drawEllipse(QPointF(12, 12), 4.5, 4.5);
    } else if (id == "tiles_minimize") {
        p.setPen(strokePen);
        p.drawRoundedRect(QRectF(3.5, 4, 7.5, 6.5), 1.5, 1.5);
        p.drawRoundedRect(QRectF(13, 4, 7.5, 6.5), 1.5, 1.5);
        p.setPen(accentPen);
        p.drawRoundedRect(QRectF(3.5, 13, 7.5, 6.5), 1.5, 1.5);
        p.drawRoundedRect(QRectF(13, 13, 7.5, 6.5), 1.5, 1.5);
    } else if (id == "tiles_restore") {
        p.setPen(mutedPen);
        p.drawRoundedRect(QRectF(4, 4, 12, 10), 1.8, 1.8);
        p.setPen(accentPen);
        p.setBrush(QColor(28, 28, 30));
        p.drawRoundedRect(QRectF(8, 9, 12, 11), 1.8, 1.8);
    } else if (id == "ppw") {
        // Preprocessing Wizard: magic wand + sparkles
        p.setPen(strokePen);
        p.drawLine(QPointF(4.5, 19.5), QPointF(15, 9));
        p.setPen(accentPen);
        p.drawLine(QPointF(15, 9), QPointF(18.5, 5.5));
        p.setPen(QPen(kGold, 1.5, Qt::SolidLine, Qt::RoundCap));
        p.drawLine(QPointF(12, 4), QPointF(12, 7));
        p.drawLine(QPointF(10.5, 5.5), QPointF(13.5, 5.5));
        p.drawLine(QPointF(19, 11), QPointF(19, 14));
        p.drawLine(QPointF(17.5, 12.5), QPointF(20.5, 12.5));
    } else if (id == "calibration") {
        // Master dark/flat calibration frame subtract/divide symbol
        p.setPen(strokePen);
        p.drawRoundedRect(QRectF(3.5, 4.5, 17, 15), 2, 2);
        p.setPen(accentPen);
        p.drawLine(QPointF(7.5, 12), QPointF(16.5, 12));
        p.setBrush(kAccent);
        p.setPen(Qt::NoPen);
        p.drawEllipse(QPointF(12, 8.2), 1.4, 1.4);
        p.drawEllipse(QPointF(12, 15.8), 1.4, 1.4);
    } else if (id == "debayer") {
        // 2x2 RGGB Bayer CFA matrix
        p.setPen(Qt::NoPen);
        p.setBrush(kRed);   p.drawRoundedRect(QRectF(4, 4, 7.2, 7.2), 1.4, 1.4);
        p.setBrush(kGreen); p.drawRoundedRect(QRectF(12.8, 4, 7.2, 7.2), 1.4, 1.4);
        p.setBrush(kGreen); p.drawRoundedRect(QRectF(4, 12.8, 7.2, 7.2), 1.4, 1.4);
        p.setBrush(kBlue);  p.drawRoundedRect(QRectF(12.8, 12.8, 7.2, 7.2), 1.4, 1.4);
    } else if (id == "star_finding") {
        // 4-point star + detection reticle
        p.setPen(mutedPen);
        p.drawEllipse(QPointF(12, 12), 7.8, 7.8);
        p.setPen(Qt::NoPen);
        p.setBrush(kGold);
        QPainterPath star;
        star.moveTo(12, 5.5); star.lineTo(13.6, 10.4); star.lineTo(18.5, 12);
        star.lineTo(13.6, 13.6); star.lineTo(12, 18.5); star.lineTo(10.4, 13.6);
        star.lineTo(5.5, 12); star.lineTo(10.4, 10.4); star.closeSubpath();
        p.drawPath(star);
    } else if (id == "register") {
        // Constellation triangle matching
        p.setPen(accentPen);
        p.drawLine(QPointF(5.5, 17), QPointF(12.5, 5.5));
        p.drawLine(QPointF(12.5, 5.5), QPointF(19, 15));
        p.drawLine(QPointF(19, 15), QPointF(5.5, 17));
        p.setPen(Qt::NoPen);
        p.setBrush(kStroke);
        p.drawEllipse(QPointF(5.5, 17), 2.1, 2.1);
        p.drawEllipse(QPointF(12.5, 5.5), 2.1, 2.1);
        p.drawEllipse(QPointF(19, 15), 2.1, 2.1);
    } else if (id == "align") {
        // Rotated frame aligning onto target frame
        p.setPen(mutedPen);
        p.save();
        p.translate(12, 12);
        p.rotate(-14);
        p.drawRoundedRect(QRectF(-6.5, -5.5, 13, 11), 1.5, 1.5);
        p.restore();
        p.setPen(accentPen);
        p.drawRoundedRect(QRectF(5.5, 6.5, 13, 11), 1.5, 1.5);
    } else if (id == "stacking") {
        // 3 stacked isometric frames
        auto drawLayer = [&](double dy, const QPen& pen) {
            p.setPen(pen);
            QPainterPath l;
            l.moveTo(12, 3.5 + dy); l.lineTo(20.5, 7.5 + dy);
            l.lineTo(12, 11.5 + dy); l.lineTo(3.5, 7.5 + dy); l.closeSubpath();
            p.drawPath(l);
        };
        drawLayer(8.0, mutedPen);
        drawLayer(4.0, strokePen);
        drawLayer(0.0, accentPen);
    } else if (id == "bge") {
        // Background gradient mesh + sample dots
        QLinearGradient grad(4, 4, 20, 20);
        grad.setColorAt(0.0, QColor(0, 188, 212, 95));
        grad.setColorAt(1.0, QColor(30, 30, 35, 30));
        p.setBrush(grad);
        p.setPen(strokePen);
        p.drawRoundedRect(QRectF(3.5, 4, 17, 16), 2, 2);
        p.setBrush(kAccent);
        p.setPen(Qt::NoPen);
        for (double gx : {7.5, 12.0, 16.5}) {
            for (double gy : {8.0, 12.0, 16.0}) {
                p.drawEllipse(QPointF(gx, gy), 1.2, 1.2);
            }
        }
    } else if (id == "platesolve") {
        // Celestial WCS coordinate reticle
        p.setPen(strokePen);
        p.drawEllipse(QPointF(12, 12), 7.5, 7.5);
        p.setPen(accentPen);
        p.drawLine(QPointF(12, 2.5), QPointF(12, 7.5));
        p.drawLine(QPointF(12, 16.5), QPointF(12, 21.5));
        p.drawLine(QPointF(2.5, 12), QPointF(7.5, 12));
        p.drawLine(QPointF(16.5, 12), QPointF(21.5, 12));
        p.setBrush(kGold);
        p.setPen(Qt::NoPen);
        p.drawEllipse(QPointF(12, 12), 1.8, 1.8);
    } else if (id == "color_calib") {
        // RGB overlapping circles
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(230, 80, 80, 175));   p.drawEllipse(QPointF(12, 8.5), 5.0, 5.0);
        p.setBrush(QColor(80, 205, 115, 175));  p.drawEllipse(QPointF(8.5, 14.5), 5.0, 5.0);
        p.setBrush(QColor(85, 155, 245, 175));  p.drawEllipse(QPointF(15.5, 14.5), 5.0, 5.0);
    } else if (id == "scnr") {
        // Green channel suppression (green circle with slash)
        p.setPen(QPen(kGreen, 2.0));
        p.setBrush(QColor(80, 200, 120, 60));
        p.drawEllipse(QPointF(12, 12), 7.2, 7.2);
        p.setPen(QPen(kStroke, 2.0, Qt::SolidLine, Qt::RoundCap));
        p.drawLine(QPointF(6.5, 17.5), QPointF(17.5, 6.5));
    } else if (id == "channel_ops") {
        // 3 vertical R/G/B bars
        p.setPen(Qt::NoPen);
        p.setBrush(kRed);   p.drawRoundedRect(QRectF(4, 5, 4.5, 14), 1.2, 1.2);
        p.setBrush(kGreen); p.drawRoundedRect(QRectF(9.75, 5, 4.5, 14), 1.2, 1.2);
        p.setBrush(kBlue);  p.drawRoundedRect(QRectF(15.5, 5, 4.5, 14), 1.2, 1.2);
    } else if (id == "frame_align") {
        // Dual frame lock
        p.setPen(strokePen);
        p.drawRoundedRect(QRectF(3.5, 4.5, 11, 10), 1.5, 1.5);
        p.setPen(accentPen);
        p.drawRoundedRect(QRectF(9.5, 9.5, 11, 10), 1.5, 1.5);
        p.drawLine(QPointF(10, 12), QPointF(14, 12));
        p.drawLine(QPointF(12, 10), QPointF(12, 14));
    } else if (id == "range_mask") {
        // Histogram curve + highlighted range band
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(220, 65, 65, 95));
        p.drawRect(QRectF(9, 5, 7, 14));
        p.setPen(strokePen);
        p.drawLine(QPointF(3.5, 19), QPointF(20.5, 19));
        p.setPen(accentPen);
        QPainterPath hist;
        hist.moveTo(4, 18.5);
        hist.cubicTo(7, 18, 9, 6, 12, 6);
        hist.cubicTo(15, 6, 16, 17, 20, 18.5);
        p.drawPath(hist);
    } else if (id == "stretching") {
        // Hyperbolic stretch curve inside frame
        p.setPen(mutedPen);
        p.drawRoundedRect(QRectF(3.5, 3.5, 17, 17), 2, 2);
        p.drawLine(QPointF(4, 20), QPointF(20, 4));
        p.setPen(accentPen);
        QPainterPath curve;
        curve.moveTo(4, 20);
        curve.cubicTo(5.5, 9, 10, 5.5, 20, 4);
        p.drawPath(curve);
    } else if (id == "pixel_math") {
        // f(x) glyph
        QFont f;
        f.setFamily("serif");
        f.setItalic(true);
        f.setBold(true);
        f.setPixelSize(13);
        p.setFont(f);
        p.setPen(accentPen);
        p.drawText(QRectF(2, 3, 20, 18), Qt::AlignCenter, "f(x)");
    } else if (id == "workflow") {
        // Connected nodes
        p.setPen(strokePen);
        p.drawLine(QPointF(7, 7), QPointF(17, 12));
        p.drawLine(QPointF(7, 17), QPointF(17, 12));
        p.setBrush(kAccent); p.setPen(Qt::NoPen);
        p.drawEllipse(QPointF(6.5, 7), 2.5, 2.5);
        p.drawEllipse(QPointF(6.5, 17), 2.5, 2.5);
        p.setBrush(kGold);
        p.drawEllipse(QPointF(17.5, 12), 2.8, 2.8);
    } else {
        // Generic plugin/tool cube
        p.setPen(strokePen);
        p.drawRoundedRect(QRectF(4.5, 4.5, 15, 15), 3, 3);
        p.setPen(accentPen);
        p.drawEllipse(QPointF(12, 12), 3.2, 3.2);
    }

    p.restore();
}

QPixmap renderMonogramPixmap(const QString& text, const QColor& color, int size) {
    QPixmap pm(size, size);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);

    QColor bg = color.isValid() ? color : kAccent2;
    QRectF r(1.5, 1.5, size - 3.0, size - 3.0);
    p.setBrush(bg);
    p.setPen(QPen(bg.lighter(135), 1.2));
    p.drawRoundedRect(r, size * 0.22, size * 0.22);

    QString label = text.trimmed().left(4);
    if (label.isEmpty()) label = "★";

    QFont f;
    f.setBold(true);
    int px = (label.size() <= 2) ? static_cast<int>(size * 0.44)
           : (label.size() == 3 ? static_cast<int>(size * 0.34)
                                : static_cast<int>(size * 0.27));
    f.setPixelSize(std::max(8, px));
    p.setFont(f);

    // Choose white or dark text depending on luminance
    const double luma = 0.299 * bg.red() + 0.587 * bg.green() + 0.114 * bg.blue();
    p.setPen(luma > 165.0 ? QColor(20, 20, 22) : Qt::white);
    p.drawText(r, Qt::AlignCenter, label);
    return pm;
}

void drawBadgePill(QPainter& p, const QString& badgeText, const QColor& badgeColor, int size) {
    QString text = badgeText.trimmed().left(5);
    if (text.isEmpty()) return;

    QColor bg = badgeColor.isValid() ? badgeColor : kAccent2;
    QFont f;
    f.setBold(true);
    f.setPixelSize(std::max(7, static_cast<int>(size * 0.29)));
    p.setFont(f);
    QFontMetrics fm(f);
    int tw = fm.horizontalAdvance(text);
    int pillW = std::min(size - 2, tw + std::max(4, size / 7));
    int pillH = std::max(9, static_cast<int>(size * 0.38));
    QRectF pillRect(size - pillW - 1, size - pillH - 1, pillW, pillH);

    p.setRenderHint(QPainter::Antialiasing, true);
    p.setBrush(bg);
    p.setPen(QPen(QColor(18, 18, 20), 1.0));
    p.drawRoundedRect(pillRect, 3.0, 3.0);

    const double luma = 0.299 * bg.red() + 0.587 * bg.green() + 0.114 * bg.blue();
    p.setPen(luma > 165.0 ? QColor(20, 20, 22) : Qt::white);
    p.drawText(pillRect, Qt::AlignCenter, text);
}

} // namespace

QVector<BuiltinIconEntry> ToolbarIconHelper::builtinIcons() {
    return {
        { "monogram",       "Text Badge / Monogram",    "Custom" },
        { "open_image",     "Open Image",               "File & Image" },
        { "open_batch",     "Open Batch",               "File & Image" },
        { "save_image",     "Save Image",               "File & Image" },
        { "export_image",   "Export Image",             "File & Image" },
        { "open_project",   "Open Project",             "File & Image" },
        { "save_project",   "Save Project",             "File & Image" },
        { "undo",           "Undo",                     "File & Image" },
        { "redo",           "Redo",                     "File & Image" },
        { "history",        "History",                  "File & Image" },
        { "clone",          "Clone",                    "File & Image" },
        { "crop",           "Crop",                     "File & Image" },
        { "mask",           "Mask",                     "File & Image" },
        { "tiles_minimize", "Minimize All Tiles",       "Workspace" },
        { "tiles_restore",  "Restore All Tiles",        "Workspace" },
        { "ppw",            "Preprocessing Wizard",     "Preprocessing" },
        { "calibration",    "Calibration",              "Preprocessing" },
        { "debayer",        "Debayering",               "Preprocessing" },
        { "star_finding",   "Star Finding",             "Preprocessing" },
        { "register",       "Star Registration",        "Preprocessing" },
        { "align",          "Alignment",                "Preprocessing" },
        { "stacking",       "Stacking",                 "Preprocessing" },
        { "bge",            "Background Extraction",    "Postprocessing" },
        { "platesolve",     "Platesolving",             "Postprocessing" },
        { "color_calib",    "Color Calibration",        "Postprocessing" },
        { "scnr",           "SCNR",                     "Postprocessing" },
        { "channel_ops",    "Channel Operations",       "Postprocessing" },
        { "frame_align",    "Frame Alignment",          "Postprocessing" },
        { "range_mask",     "Range Mask",               "Postprocessing" },
        { "stretching",     "Stretching",               "Postprocessing" },
        { "pixel_math",     "Pixel Math",               "Postprocessing" },
        { "workflow",       "Workflow",                 "Automation" },
        { "plugin",         "Plugin / Tool",            "Plugins" }
    };
}

QString ToolbarIconHelper::defaultIconIdForTarget(const QString& targetId) {
    static const QMap<QString, QString> kMap = {
        { "file.open_image",      "open_image" },
        { "file.open_batch",      "open_batch" },
        { "file.save_image",      "save_image" },
        { "file.export_image",    "export_image" },
        { "file.open_project",    "open_project" },
        { "file.save_project",    "save_project" },
        { "image.undo",           "undo" },
        { "image.redo",           "redo" },
        { "image.history",        "history" },
        { "image.clone",          "clone" },
        { "image.crop",           "crop" },
        { "image.show_mask",      "mask" },
        { "workspace.minimize_all", "tiles_minimize" },
        { "workspace.restore_all",  "tiles_restore" },
        { "PPW",                  "ppw" },
        { "Workflow",             "workflow" },
        { "Calibration",          "calibration" },
        { "Debayer",              "debayer" },
        { "StarFinding",          "star_finding" },
        { "Register",             "register" },
        { "Align",                "align" },
        { "Stacking",             "stacking" },
        { "BackgroundExtraction", "bge" },
        { "Platesolve",           "platesolve" },
        { "ColorCalibration",     "color_calib" },
        { "SCNR",                 "scnr" },
        { "ChannelOperations",    "channel_ops" },
        { "FrameAlignment",       "frame_align" },
        { "RangeMask",            "range_mask" },
        { "Stretching",           "stretching" },
        { "PixelMath",            "pixel_math" }
    };
    return kMap.value(targetId, "plugin");
}

QVector<QColor> ToolbarIconHelper::presetBadgeColors() {
    return {
        QColor("#007acc"), // BLastro Blue
        QColor("#00acc1"), // Cyan
        QColor("#2e7d32"), // Emerald
        QColor("#d84315"), // Deep Orange
        QColor("#c62828"), // Crimson
        QColor("#6a1b9a"), // Violet
        QColor("#ad1457"), // Magenta
        QColor("#f9a825"), // Amber
        QColor("#455a64")  // Slate
    };
}

QIcon ToolbarIconHelper::buildIcon(const QString& iconId,
                                   const QString& badgeText,
                                   const QColor& badgeColor,
                                   const QString& fallbackMonogram) {
    QIcon result;
    const QString effectiveId = iconId.trimmed();

    for (int size : {24, 48}) {
        QPixmap pm(size, size);
        pm.fill(Qt::transparent);

        if (effectiveId == "monogram") {
            QString txt = badgeText.trimmed().isEmpty() ? fallbackMonogram : badgeText.trimmed();
            pm = renderMonogramPixmap(txt, badgeColor, size);
        } else if (!effectiveId.isEmpty() && (effectiveId.startsWith(":/") || QFileInfo::exists(effectiveId))) {
            QIcon fileIcon(effectiveId);
            pm = fileIcon.pixmap(size, size);
            if (pm.isNull()) {
                pm = QPixmap(size, size);
                pm.fill(Qt::transparent);
                QPainter p(&pm);
                drawBuiltinVector(p, "plugin", size);
            }
            if (!badgeText.trimmed().isEmpty()) {
                QPainter p(&pm);
                drawBadgePill(p, badgeText, badgeColor, size);
            }
        } else {
            QPainter p(&pm);
            drawBuiltinVector(p, effectiveId.isEmpty() ? "plugin" : effectiveId, size);
            if (!badgeText.trimmed().isEmpty()) {
                drawBadgePill(p, badgeText, badgeColor, size);
            }
        }
        result.addPixmap(pm);
    }

    return result;
}

} // namespace blastro
