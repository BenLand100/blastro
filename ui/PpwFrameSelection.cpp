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


#include "ui/PreprocessingWizardDialog.h"
#include "ui/MainWindow.h"
#include "ui/WorkspaceImageWindow.h"
#include "ui/BatchImageWidget.h"
#include "algorithms/PreprocessingPipeline.h"
#include "core/Logger.h"
#include "core/Preferences.h"
#include "core/TempDirectory.h"
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QFormLayout>
#include <QGroupBox>
#include <QFileDialog>
#include <QMessageBox>
#include <QMdiSubWindow>
#include <QMainWindow>
#include <QMdiArea>
#include <QHeaderView>
#include <QLabel>
#include <QDirIterator>
#include <QFileInfo>
#include <QListView>
#include <QTreeView>
#include <QSplitter>
#include <QKeyEvent>
#include <QEvent>
#include <QCloseEvent>
#include <QResizeEvent>
#include <QStyledItemDelegate>
#include <QStyleOptionViewItem>
#include <algorithm>
#include <cmath>

namespace blastro {

class NumericTableWidgetItem : public QTableWidgetItem {
public:
    explicit NumericTableWidgetItem(const QString& text, double sortValue)
        : QTableWidgetItem(text) {
        setData(Qt::UserRole + 1, sortValue);
    }

    bool operator<(const QTableWidgetItem& other) const override {
        return data(Qt::UserRole + 1).toDouble() < other.data(Qt::UserRole + 1).toDouble();
    }
};

class CheckStateTableWidgetItem : public QTableWidgetItem {
public:
    bool operator<(const QTableWidgetItem& other) const override {
        return checkState() < other.checkState();
    }
};

static double computeMedianVec(std::vector<double> vals) {
    if (vals.empty()) return 0.0;
    size_t mid = vals.size() / 2;
    std::nth_element(vals.begin(), vals.begin() + mid, vals.end());
    double m = vals[mid];
    if (vals.size() % 2 == 0) {
        auto it = std::max_element(vals.begin(), vals.begin() + mid);
        m = 0.5 * (m + *it);
    }
    return m;
}

static double computeMadVec(const std::vector<double>& vals, double med) {
    if (vals.empty()) return 0.0;
    std::vector<double> dev;
    dev.reserve(vals.size());
    for (double v : vals) dev.push_back(std::abs(v - med));
    return computeMedianVec(std::move(dev));
}


void PreprocessingWizardDialog::onMetricChanged(int index) {
    if (!m_workspace.contains(m_registeredLightsName)) return;
    auto batch = std::get<ImageBatchPtr>(m_workspace.getElement(m_registeredLightsName));

    std::string metric = m_metricCombo->itemData(index).toString().toStdString();
    if (metric.empty()) {
        metric = "starCount";
        if (index == 1) metric = "fwhm";
        else if (index == 2) metric = "snr";
        else if (index == 3) metric = "skyBackground";
    }

    m_plotWidget->setBatch(batch, metric);

    std::string rangeKey = m_registeredLightsName + "_" + metric;
    if (m_filterRanges.find(rangeKey) == m_filterRanges.end()) {
        m_filterRanges[rangeKey] = { m_plotWidget->absoluteMin(), m_plotWidget->absoluteMax() };
    }
    auto range = m_filterRanges[rangeKey];

    int decimals = 2;
    double step = 0.5;
    if (metric == "starCount") {
        decimals = 0;
        step = 1.0;
    } else if (metric == "skyBackground") {
        decimals = 5;
        step = 0.001;
    }

    m_minSpin->blockSignals(true);
    m_maxSpin->blockSignals(true);
    m_minSpin->setDecimals(decimals);
    m_maxSpin->setDecimals(decimals);
    m_minSpin->setSingleStep(step);
    m_maxSpin->setSingleStep(step);
    m_minSpin->setRange(m_plotWidget->absoluteMin(), m_plotWidget->absoluteMax());
    m_maxSpin->setRange(m_plotWidget->absoluteMin(), m_plotWidget->absoluteMax());
    m_minSpin->setValue(range.first);
    m_maxSpin->setValue(range.second);
    m_minSpin->blockSignals(false);
    m_maxSpin->blockSignals(false);

    m_plotWidget->setFilterRange(range.first, range.second);
}

void PreprocessingWizardDialog::onRangeChanged(double minVal, double maxVal) {
    m_plotWidget->setFilterRange(minVal, maxVal);

    if (!m_workspace.contains(m_registeredLightsName)) return;
    auto batch = std::get<ImageBatchPtr>(m_workspace.getElement(m_registeredLightsName));
    std::string metric = m_plotWidget->currentMetric();

    std::string rangeKey = m_registeredLightsName + "_" + metric;
    m_filterRanges[rangeKey] = {minVal, maxVal};

    const std::vector<std::string> metrics = {"starCount", "fwhm", "snr", "skyBackground"};
    std::vector<bool> matches(batch->count(), true);
    for (int i = 0; i < batch->count(); ++i) {
        auto meta = batch->frameMetadata(i);
        bool match = true;
        if (!meta.registered) {
            match = false;
        } else {
            for (const auto& m : metrics) {
                std::string key = m_registeredLightsName + "_" + m;
                if (m_filterRanges.find(key) == m_filterRanges.end()) {
                    m_filterRanges[key] = getAbsoluteRangeForBatch(batch, m);
                }
                auto range = m_filterRanges[key];
                double val = 0.0;
                if (m == "starCount") val = meta.starCount;
                else if (m == "fwhm") val = meta.fwhm;
                else if (m == "snr") val = meta.snr;
                else if (m == "skyBackground") val = meta.skyBackground;

                if (val < range.first - 1e-9 || val > range.second + 1e-9) {
                    match = false;
                    break;
                }
            }
        }
        matches[i] = match;
        batch->setFrameSelected(i, match);
    }

    m_selectionTable->blockSignals(true);
    for (int row = 0; row < m_selectionTable->rowCount(); ++row) {
        QTableWidgetItem* checkItem = m_selectionTable->item(row, 0);
        if (!checkItem) continue;
        int frameIdx = checkItem->data(Qt::UserRole).toInt();
        if (frameIdx < 0 || frameIdx >= batch->count()) continue;
        auto meta = batch->frameMetadata(frameIdx);
        if (!meta.registered) {
            checkItem->setCheckState(Qt::Unchecked);
            checkItem->setFlags(Qt::ItemIsSelectable);
        } else {
            checkItem->setCheckState(matches[frameIdx] ? Qt::Checked : Qt::Unchecked);
            checkItem->setFlags(Qt::ItemIsSelectable | Qt::ItemIsEnabled | Qt::ItemIsUserCheckable);
        }
    }
    m_selectionTable->blockSignals(false);

    notifyBatchViewsUpdated();
}


void PreprocessingWizardDialog::saveCurrentSelectionStates() {
    if (m_registeredLightsName.empty() || !m_workspace.contains(m_registeredLightsName)) return;
    auto batch = std::get<ImageBatchPtr>(m_workspace.getElement(m_registeredLightsName));
    for (int row = 0; row < m_selectionTable->rowCount(); ++row) {
        if (QTableWidgetItem* checkItem = m_selectionTable->item(row, 0)) {
            int frameIdx = checkItem->data(Qt::UserRole).toInt();
            if (frameIdx >= 0 && frameIdx < batch->count()) {
                bool checked = (checkItem->checkState() == Qt::Checked);
                batch->setFrameSelected(frameIdx, checked);
            }
        }
    }
}

void PreprocessingWizardDialog::onFilterSelectionChanged(int index) {
    if (index < 0 || index >= static_cast<int>(m_activeFilters.size())) return;
    
    // 1. Save current state
    saveCurrentSelectionStates();
    
    // 2. Load new filter
    QString filter = m_activeFilters[index];
    
    std::string prefix = m_outPrefixEdit->text().toStdString();
    if (!prefix.empty() && prefix.back() != '_') {
        prefix += "_";
    }
    m_registeredLightsName = (prefix + "preprocessed_lights_" + filter.toStdString());
    
    if (m_workspace.contains(m_registeredLightsName)) {
        auto batch = std::get<ImageBatchPtr>(m_workspace.getElement(m_registeredLightsName));
        
        onMetricChanged(m_metricCombo->currentIndex());

        // Compute non-destructive per-batch robust statistics (median & MAD) for visual outlier cues
        std::vector<double> starCounts, fwhms, snrs, skyBgs;
        for (int i = 0; i < batch->count(); ++i) {
            auto meta = batch->frameMetadata(i);
            if (!meta.registered) continue;
            if (meta.starCount > 0) starCounts.push_back(meta.starCount);
            if (meta.fwhm > 0.0) fwhms.push_back(meta.fwhm);
            if (meta.snr > 0.0) snrs.push_back(meta.snr);
            if (meta.skyBackground > 0.0) skyBgs.push_back(meta.skyBackground);
        }
        const double medStars = computeMedianVec(starCounts);
        const double madStars = 1.4826 * computeMadVec(starCounts, medStars);
        const double medFwhm  = computeMedianVec(fwhms);
        const double madFwhm  = 1.4826 * computeMadVec(fwhms, medFwhm);
        const double medSnr   = computeMedianVec(snrs);
        const double madSnr   = 1.4826 * computeMadVec(snrs, medSnr);
        const double medSky   = computeMedianVec(skyBgs);
        const double madSky   = 1.4826 * computeMadVec(skyBgs, medSky);
        const bool haveEnoughForOutliers = (starCounts.size() >= 4);

        // Populate selection table (disable sorting during bulk insert)
        bool wasSorting = m_selectionTable->isSortingEnabled();
        m_selectionTable->setSortingEnabled(false);
        m_selectionTable->setRowCount(0);
        m_selectionTable->blockSignals(true);

        const std::vector<std::string> metrics = {"starCount", "fwhm", "snr", "skyBackground"};
        const QColor warnRowBg(255, 193, 7, 32);
        const QColor warnText("#FFB74D");
        const QColor errText("#F44336");

        for (int i = 0; i < batch->count(); ++i) {
            m_selectionTable->insertRow(i);
            
            auto* checkItem = new CheckStateTableWidgetItem();
            checkItem->setData(Qt::UserRole, i);
            auto meta = batch->frameMetadata(i);
            bool match = batch->isFrameSelected(i);
            if (!meta.registered) {
                match = false;
            } else {
                for (const auto& m : metrics) {
                    std::string key = m_registeredLightsName + "_" + m;
                    if (m_filterRanges.find(key) == m_filterRanges.end()) {
                        m_filterRanges[key] = getAbsoluteRangeForBatch(batch, m);
                    }
                    auto range = m_filterRanges[key];
                    double val = 0.0;
                    if (m == "starCount") val = meta.starCount;
                    else if (m == "fwhm") val = meta.fwhm;
                    else if (m == "snr") val = meta.snr;
                    else if (m == "skyBackground") val = meta.skyBackground;

                    if (val < range.first - 1e-9 || val > range.second + 1e-9) {
                        match = false;
                        break;
                    }
                }
            }
            if (!meta.registered) {
                checkItem->setCheckState(Qt::Unchecked);
                checkItem->setFlags(Qt::ItemIsSelectable);
            } else {
                checkItem->setCheckState(match ? Qt::Checked : Qt::Unchecked);
                checkItem->setFlags(Qt::ItemIsSelectable | Qt::ItemIsEnabled | Qt::ItemIsUserCheckable);
            }
            m_selectionTable->setItem(i, 0, checkItem);
            
            QTableWidgetItem* nameItem = new QTableWidgetItem(QString::fromStdString(batch->frameName(i)));
            nameItem->setFlags(Qt::ItemIsSelectable | Qt::ItemIsEnabled);
            m_selectionTable->setItem(i, 1, nameItem);

            QString dateStr = meta.dateObs.empty() ? "-" : QString::fromStdString(meta.dateObs);
            QTableWidgetItem* dateItem = new QTableWidgetItem(dateStr);
            dateItem->setFlags(Qt::ItemIsSelectable | Qt::ItemIsEnabled);
            m_selectionTable->setItem(i, 2, dateItem);
            
            auto* starCountItem = new NumericTableWidgetItem(QString::number(meta.starCount), static_cast<double>(meta.starCount));
            starCountItem->setFlags(Qt::ItemIsSelectable | Qt::ItemIsEnabled);
            m_selectionTable->setItem(i, 3, starCountItem);
            
            auto* fwhmItem = new NumericTableWidgetItem(QString::number(meta.fwhm, 'f', 2), meta.fwhm);
            fwhmItem->setFlags(Qt::ItemIsSelectable | Qt::ItemIsEnabled);
            m_selectionTable->setItem(i, 4, fwhmItem);
            
            auto* snrItem = new NumericTableWidgetItem(QString::number(meta.snr, 'f', 2), meta.snr);
            snrItem->setFlags(Qt::ItemIsSelectable | Qt::ItemIsEnabled);
            m_selectionTable->setItem(i, 5, snrItem);

            auto* skyItem = new NumericTableWidgetItem(
                meta.skyBackground > 0.0 ? QString::number(meta.skyBackground, 'f', 5) : "-",
                meta.skyBackground);
            skyItem->setFlags(Qt::ItemIsSelectable | Qt::ItemIsEnabled);
            m_selectionTable->setItem(i, 6, skyItem);

            // Non-destructive visual outlier flags
            QStringList flags;
            QStringList flagDetails;
            if (!meta.registered) {
                flags << "Unregistered";
                flagDetails << "Registration failed; frame cannot be aligned.";
            } else if (haveEnoughForOutliers) {
                if (medStars > 0.0 && (meta.starCount < 0.5 * medStars || (madStars > 0.0 && meta.starCount < medStars - 3.5 * madStars))) {
                    flags << "Low Stars";
                    flagDetails << QString("Stars %1 vs batch median %2").arg(meta.starCount).arg(medStars, 0, 'f', 0);
                }
                if (medFwhm > 0.0 && meta.fwhm > medFwhm * 1.15 && (madFwhm > 0.0 ? meta.fwhm > medFwhm + 3.0 * madFwhm : meta.fwhm > medFwhm * 1.25)) {
                    flags << "High FWHM";
                    flagDetails << QString("FWHM %1 vs batch median %2").arg(meta.fwhm, 0, 'f', 2).arg(medFwhm, 0, 'f', 2);
                }
                if (medSnr > 0.0 && meta.snr > 0.0 && meta.snr < medSnr * 0.80 && (madSnr > 0.0 ? meta.snr < medSnr - 3.0 * madSnr : meta.snr < medSnr * 0.75)) {
                    flags << "Low SNR";
                    flagDetails << QString("SNR %1 vs batch median %2").arg(meta.snr, 0, 'f', 1).arg(medSnr, 0, 'f', 1);
                }
                if (medSky > 0.0 && meta.skyBackground > medSky * 1.20 && (madSky > 0.0 ? meta.skyBackground > medSky + 3.0 * madSky : meta.skyBackground > medSky * 1.35)) {
                    flags << "High Sky";
                    flagDetails << QString("Sky Bg %1 vs batch median %2").arg(meta.skyBackground, 0, 'f', 5).arg(medSky, 0, 'f', 5);
                }
            }

            QTableWidgetItem* flagItem = new QTableWidgetItem(flags.join(", "));
            flagItem->setFlags(Qt::ItemIsSelectable | Qt::ItemIsEnabled);
            if (!flags.isEmpty()) {
                flagItem->setForeground(meta.registered ? warnText : errText);
                flagItem->setToolTip(flagDetails.join("\n"));
                if (meta.registered) {
                    for (int c = 0; c < m_selectionTable->columnCount(); ++c) {
                        if (auto* cell = m_selectionTable->item(i, c)) {
                            cell->setBackground(warnRowBg);
                        }
                    }
                }
            }
            m_selectionTable->setItem(i, 7, flagItem);
        }
        m_selectionTable->blockSignals(false);
        m_selectionTable->setSortingEnabled(wasSorting);
        m_selectionTable->resizeColumnsToContents();
    }
}

std::pair<double, double> PreprocessingWizardDialog::getAbsoluteRangeForBatch(ImageBatchPtr batch, const std::string& metric) {
    if (!batch || batch->count() == 0) return {0.0, 1.0};
    int count = batch->count();
    double minVal = std::numeric_limits<double>::max();
    double maxVal = -std::numeric_limits<double>::max();
    for (int i = 0; i < count; ++i) {
        auto meta = batch->frameMetadata(i);
        double v = 0.0;
        if (metric == "starCount") v = meta.starCount;
        else if (metric == "fwhm") v = meta.fwhm;
        else if (metric == "snr") v = meta.snr;
        else if (metric == "skyBackground") v = meta.skyBackground;

        if (v < minVal) minVal = v;
        if (v > maxVal) maxVal = v;
    }
    if (minVal == maxVal) {
        double pad = (metric == "skyBackground") ? 1e-4 : 1.0;
        minVal -= pad;
        maxVal += pad;
    }
    return {minVal, maxVal};
}

void PreprocessingWizardDialog::onSpinBoxChanged() {
    onRangeChanged(m_minSpin->value(), m_maxSpin->value());
}


void PreprocessingWizardDialog::onSelectionCellDoubleClicked(int row, int column) {
    Q_UNUSED(column);
    if (!m_workspace.contains(m_registeredLightsName)) return;
    auto batch = std::get<ImageBatchPtr>(m_workspace.getElement(m_registeredLightsName));
    QTableWidgetItem* checkItem = m_selectionTable->item(row, 0);
    if (!checkItem) return;
    int frameIdx = checkItem->data(Qt::UserRole).toInt();
    if (frameIdx < 0 || frameIdx >= batch->count()) return;

    saveCurrentSelectionStates();

    QMainWindow* mainWin = nullptr;
    QWidget* w = parentWidget();
    while (w) {
        if (auto* mw = qobject_cast<QMainWindow*>(w)) {
            mainWin = mw;
            break;
        }
        w = w->parentWidget();
    }
    
    if (auto* mw = qobject_cast<MainWindow*>(mainWin)) {
        QString batchName = QString::fromStdString(m_registeredLightsName);
        
        QMdiSubWindow* subWin = mw->m_workspaceArea->addElementView(batchName, batch);
        if (subWin) {
            subWin->setFocus();
            if (auto* win = qobject_cast<WorkspaceImageWindow*>(subWin->widget())) {
                if (auto* bw = qobject_cast<BatchImageWidget*>(win->viewportWidget())) {
                    bw->setCurrentIndex(frameIdx);
                }
            }
        }
    }
}

void PreprocessingWizardDialog::onSelectionTableItemChanged(QTableWidgetItem* item) {
    if (!item || item->column() != 0) return;
    if (m_registeredLightsName.empty() || !m_workspace.contains(m_registeredLightsName)) return;
    auto batch = std::get<ImageBatchPtr>(m_workspace.getElement(m_registeredLightsName));
    int frameIdx = item->data(Qt::UserRole).toInt();
    if (frameIdx < 0 || frameIdx >= batch->count()) return;
    
    bool checked = (item->checkState() == Qt::Checked);
    batch->setFrameSelected(frameIdx, checked);
    m_plotWidget->update();
    
    notifyBatchViewsUpdated();
}

void PreprocessingWizardDialog::onSelectionCurrentRowChanged(int currentRow, int currentColumn, int previousRow, int previousColumn) {
    Q_UNUSED(currentColumn);
    Q_UNUSED(previousRow);
    Q_UNUSED(previousColumn);
    if (currentRow < 0 || m_registeredLightsName.empty() || !m_workspace.contains(m_registeredLightsName)) {
        m_plotWidget->setHighlightIndex(-1);
        return;
    }
    QTableWidgetItem* checkItem = m_selectionTable->item(currentRow, 0);
    if (!checkItem) return;
    auto batch = std::get<ImageBatchPtr>(m_workspace.getElement(m_registeredLightsName));
    int frameIdx = checkItem->data(Qt::UserRole).toInt();
    if (frameIdx < 0 || frameIdx >= batch->count()) return;

    m_plotWidget->setHighlightIndex(frameIdx);

    // If a BatchImageWidget viewer is already open for this batch, blink directly to this frame
    QMainWindow* mainWin = nullptr;
    QWidget* w = parentWidget();
    while (w) {
        if (auto* mw = qobject_cast<QMainWindow*>(w)) {
            mainWin = mw;
            break;
        }
        w = w->parentWidget();
    }
    if (mainWin) {
        for (auto* bw : mainWin->findChildren<BatchImageWidget*>()) {
            if (bw->batch() == batch) {
                bw->setCurrentIndex(frameIdx);
            }
        }
    }
}


void PreprocessingWizardDialog::notifyBatchViewsUpdated() {
    if (m_registeredLightsName.empty() || !m_workspace.contains(m_registeredLightsName)) return;
    auto batch = std::get<ImageBatchPtr>(m_workspace.getElement(m_registeredLightsName));
    QMainWindow* mainWin = nullptr;
    QWidget* w = parentWidget();
    while (w) {
        if (auto* mw = qobject_cast<QMainWindow*>(w)) {
            mainWin = mw;
            break;
        }
        w = w->parentWidget();
    }
    if (mainWin) {
        for (auto* bw : mainWin->findChildren<BatchImageWidget*>()) {
            if (bw->batch() == batch) {
                bw->notifyBatchUpdated();
            }
        }
    }
}


} // namespace blastro
