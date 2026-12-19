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

#include "ui/BatchFilterDialog.h"
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QStringList>

namespace blastro {

BatchFilterDialog::BatchFilterDialog(ImageBatchPtr batch, int currentFrameIdx, QWidget* parent)
    : QDialog(parent),
      m_batch(batch),
      m_currentFrameIdx(currentFrameIdx),
      m_plotWidget(new StatsPlotWidget(this)),
      m_metricCombo(new QComboBox(this)),
      m_minSpin(new QDoubleSpinBox(this)),
      m_maxSpin(new QDoubleSpinBox(this)),
      m_summaryLabel(new QLabel(this)) {

    setWindowTitle("Batch Statistics & Filtering");
    resize(740, 460);
    setStyleSheet("background-color: #2b2b2b; color: #ffffff; font-family: monospace; font-size: 11px;");

    QVBoxLayout* mainLayout = new QVBoxLayout(this);
    mainLayout->setContentsMargins(15, 15, 15, 15);
    mainLayout->setSpacing(12);

    // 1. Plot widget
    m_plotWidget->setHighlightIndex(m_currentFrameIdx);
    mainLayout->addWidget(m_plotWidget, 1); // Expand to fill

    // 2. Control Layout
    QWidget* controlWidget = new QWidget(this);
    controlWidget->setStyleSheet("background-color: #242424; border: 1px solid #3c3c3c; border-radius: 4px;");
    QHBoxLayout* controlLayout = new QHBoxLayout(controlWidget);
    controlLayout->setContentsMargins(10, 8, 10, 8);
    controlLayout->setSpacing(15);

    // Populate only metrics available on this batch
    bool hasRegistered = false;
    bool hasSkyBg = false;
    if (m_batch) {
        for (int i = 0; i < m_batch->count(); ++i) {
            FrameMetadata meta = m_batch->frameMetadata(i);
            if (meta.registered) hasRegistered = true;
            if (meta.skyBackground > 0.0) hasSkyBg = true;
            if (hasRegistered && hasSkyBg) break;
        }
    }

    m_availableMetrics.push_back({"Star Count", "starCount"});
    m_availableMetrics.push_back({"FWHM", "fwhm"});
    m_availableMetrics.push_back({"SNR", "snr"});
    if (hasSkyBg || (m_batch && m_batch->hasMetricFilter("skyBackground"))) {
        m_availableMetrics.push_back({"Sky Background", "skyBackground"});
    }
    if (hasRegistered || (m_batch && (m_batch->hasMetricFilter("dx") || m_batch->hasMetricFilter("dy") || m_batch->hasMetricFilter("theta")))) {
        m_availableMetrics.push_back({"dx Shift", "dx"});
        m_availableMetrics.push_back({"dy Shift", "dy"});
        m_availableMetrics.push_back({"Rotation (degrees)", "theta"});
    }

    for (const auto& entry : m_availableMetrics) {
        m_metricCombo->addItem(entry.first, QString::fromStdString(entry.second));
    }
    updateMetricComboLabels();

    m_metricCombo->setStyleSheet(
        "QComboBox { background-color: #3a3a3a; color: #fff; border: 1px solid #555; padding: 3px 8px; border-radius: 3px; min-width: 165px; }"
        "QComboBox QAbstractItemView { background-color: #3a3a3a; color: #fff; selection-background-color: #007acc; }"
    );
    controlLayout->addWidget(new QLabel("Plot Metric:", this));
    controlLayout->addWidget(m_metricCombo);

    // Threshold SpinBoxes
    m_minSpin->setDecimals(3);
    m_minSpin->setSingleStep(0.1);
    m_minSpin->setStyleSheet("QDoubleSpinBox { background-color: #3a3a3a; color: #fff; border: 1px solid #555; padding: 2px 5px; border-radius: 3px; }");

    m_maxSpin->setDecimals(3);
    m_maxSpin->setSingleStep(0.1);
    m_maxSpin->setStyleSheet("QDoubleSpinBox { background-color: #3a3a3a; color: #fff; border: 1px solid #555; padding: 2px 5px; border-radius: 3px; }");

    controlLayout->addWidget(new QLabel("Min:", this));
    controlLayout->addWidget(m_minSpin);
    controlLayout->addWidget(new QLabel("Max:", this));
    controlLayout->addWidget(m_maxSpin);

    mainLayout->addWidget(controlWidget);

    // 3. Bottom controls
    QHBoxLayout* bottomLayout = new QHBoxLayout();
    bottomLayout->setSpacing(8);

    m_summaryLabel->setStyleSheet("font-weight: bold; font-size: 11px; color: #ccc;");
    bottomLayout->addWidget(m_summaryLabel, 1); // Stretches to fill left

    QString btnStyle =
        "QPushButton { background-color: #3a3a3a; color: #fff; border: 1px solid #555; padding: 5px 10px; border-radius: 3px; font-weight: bold; }"
        "QPushButton:hover { background-color: #4a4a4a; }"
        "QPushButton:pressed { background-color: #007acc; }";

    QPushButton* resetFiltersBtn = new QPushButton("Reset Filters", this);
    QPushButton* allBtn = new QPushButton("Check All", this);
    QPushButton* noneBtn = new QPushButton("Uncheck All", this);
    QPushButton* invertBtn = new QPushButton("Invert", this);
    QPushButton* closeBtn = new QPushButton("Close", this);

    resetFiltersBtn->setStyleSheet(btnStyle);
    resetFiltersBtn->setToolTip("Clear all metric range filters while preserving manual checkboxes");
    allBtn->setStyleSheet(btnStyle);
    allBtn->setToolTip("Check all frames' manual inclusion checkboxes");
    noneBtn->setStyleSheet(btnStyle);
    noneBtn->setToolTip("Uncheck all frames' manual inclusion checkboxes");
    invertBtn->setStyleSheet(btnStyle);
    invertBtn->setToolTip("Invert all frames' manual inclusion checkboxes");
    closeBtn->setStyleSheet("QPushButton { background-color: #007acc; color: #fff; border: 1px solid #005a9e; padding: 5px 15px; border-radius: 3px; font-weight: bold; }"
                            "QPushButton:hover { background-color: #008be5; }"
                            "QPushButton:pressed { background-color: #005a9e; }");

    bottomLayout->addWidget(resetFiltersBtn);
    bottomLayout->addWidget(allBtn);
    bottomLayout->addWidget(noneBtn);
    bottomLayout->addWidget(invertBtn);
    bottomLayout->addWidget(closeBtn);

    mainLayout->addLayout(bottomLayout);

    // Wire up events
    connect(m_metricCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, &BatchFilterDialog::onMetricChanged);
    connect(m_plotWidget, &StatsPlotWidget::rangeChanged, this, &BatchFilterDialog::onRangeChanged);
    connect(m_plotWidget, &StatsPlotWidget::pointClicked, this, [this](int index) {
        if (m_batch && index >= 0 && index < m_batch->count()) {
            bool currentManual = m_batch->isFrameManuallySelected(index);
            m_batch->setFrameManuallySelected(index, !currentManual);
            m_plotWidget->update();
            updateLabels();
            emit selectionChanged();
        }
    });

    connect(m_minSpin, qOverload<double>(&QDoubleSpinBox::valueChanged), this, &BatchFilterDialog::onSpinBoxChanged);
    connect(m_maxSpin, qOverload<double>(&QDoubleSpinBox::valueChanged), this, &BatchFilterDialog::onSpinBoxChanged);

    connect(resetFiltersBtn, &QPushButton::clicked, this, &BatchFilterDialog::resetAllFilters);
    connect(allBtn, &QPushButton::clicked, this, &BatchFilterDialog::selectAll);
    connect(noneBtn, &QPushButton::clicked, this, &BatchFilterDialog::deselectAll);
    connect(invertBtn, &QPushButton::clicked, this, &BatchFilterDialog::invertSelection);
    connect(closeBtn, &QPushButton::clicked, this, &QDialog::accept);

    // Initial load (preserves any existing metric filters on m_batch)
    onMetricChanged(0);
}

void BatchFilterDialog::onMetricChanged(int index) {
    Q_UNUSED(index);
    std::string metric = m_metricCombo->currentData().toString().toStdString();
    m_plotWidget->setBatch(m_batch, metric);

    updateSpinBoxRanges();

    std::pair<double, double> range = {m_plotWidget->dataMin(), m_plotWidget->dataMax()};
    if (m_batch && m_batch->hasMetricFilter(metric)) {
        range = m_batch->metricFilter(metric);
    }

    // Sync spinbox values to plot's filter range
    m_minSpin->blockSignals(true);
    m_maxSpin->blockSignals(true);
    m_minSpin->setValue(range.first);
    m_maxSpin->setValue(range.second);
    m_minSpin->blockSignals(false);
    m_maxSpin->blockSignals(false);

    m_plotWidget->setFilterRange(range.first, range.second);
    updateLabels();
}

void BatchFilterDialog::updateSpinBoxRanges() {
    std::string metric = m_metricCombo->currentData().toString().toStdString();
    double absMin = m_plotWidget->absoluteMin();
    double absMax = m_plotWidget->absoluteMax();

    double diff = absMax - absMin;
    int decimals = 2;
    double step = 1.0;

    if (metric == "starCount") {
        decimals = 0;
        step = 1.0;
    } else if (metric == "skyBackground") {
        decimals = 5;
        step = 0.0001;
    } else if (diff < 0.1) {
        decimals = 4;
        step = 0.0001;
    } else if (diff < 1.0) {
        decimals = 3;
        step = 0.001;
    } else if (diff < 10.0) {
        decimals = 2;
        step = 0.01;
    } else if (diff < 100.0) {
        decimals = 2;
        step = 0.1;
    }

    m_minSpin->blockSignals(true);
    m_maxSpin->blockSignals(true);

    m_minSpin->setDecimals(decimals);
    m_minSpin->setRange(absMin, absMax);
    m_minSpin->setSingleStep(step);

    m_maxSpin->setDecimals(decimals);
    m_maxSpin->setRange(absMin, absMax);
    m_maxSpin->setSingleStep(step);

    m_minSpin->blockSignals(false);
    m_maxSpin->blockSignals(false);
}

void BatchFilterDialog::onRangeChanged(double minVal, double maxVal) {
    m_minSpin->blockSignals(true);
    m_maxSpin->blockSignals(true);
    m_minSpin->setValue(minVal);
    m_maxSpin->setValue(maxVal);
    m_minSpin->blockSignals(false);
    m_maxSpin->blockSignals(false);

    applyFilterRange(minVal, maxVal);
}

void BatchFilterDialog::onSpinBoxChanged() {
    double minVal = m_minSpin->value();
    double maxVal = m_maxSpin->value();

    if (minVal > maxVal) {
        minVal = maxVal;
        m_minSpin->blockSignals(true);
        m_minSpin->setValue(minVal);
        m_minSpin->blockSignals(false);
    }

    m_plotWidget->setFilterRange(minVal, maxVal);
    applyFilterRange(minVal, maxVal);
}

void BatchFilterDialog::applyFilterRange(double minVal, double maxVal) {
    if (!m_batch) return;

    std::string metric = m_metricCombo->currentData().toString().toStdString();
    m_batch->setMetricFilter(metric, minVal, maxVal);

    updateMetricComboLabels();
    m_plotWidget->update();
    updateLabels();
    emit selectionChanged();
}

void BatchFilterDialog::resetAllFilters() {
    if (!m_batch) return;
    m_batch->clearAllMetricFilters();

    double minVal = m_plotWidget->dataMin();
    double maxVal = m_plotWidget->dataMax();

    m_minSpin->blockSignals(true);
    m_maxSpin->blockSignals(true);
    m_minSpin->setValue(minVal);
    m_maxSpin->setValue(maxVal);
    m_minSpin->blockSignals(false);
    m_maxSpin->blockSignals(false);

    m_plotWidget->setFilterRange(minVal, maxVal);
    updateMetricComboLabels();
    m_plotWidget->update();
    updateLabels();
    emit selectionChanged();
}

void BatchFilterDialog::selectAll() {
    if (!m_batch) return;
    int count = m_batch->count();
    for (int i = 0; i < count; ++i) {
        m_batch->setFrameManuallySelected(i, true);
    }
    m_plotWidget->update();
    updateLabels();
    emit selectionChanged();
}

void BatchFilterDialog::deselectAll() {
    if (!m_batch) return;
    int count = m_batch->count();
    for (int i = 0; i < count; ++i) {
        m_batch->setFrameManuallySelected(i, false);
    }
    m_plotWidget->update();
    updateLabels();
    emit selectionChanged();
}

void BatchFilterDialog::invertSelection() {
    if (!m_batch) return;
    int count = m_batch->count();
    for (int i = 0; i < count; ++i) {
        bool current = m_batch->isFrameManuallySelected(i);
        m_batch->setFrameManuallySelected(i, !current);
    }
    m_plotWidget->update();
    updateLabels();
    emit selectionChanged();
}

void BatchFilterDialog::updateMetricComboLabels() {
    if (!m_batch) return;
    for (int i = 0; i < static_cast<int>(m_availableMetrics.size()); ++i) {
        QString label = m_availableMetrics[i].first;
        if (m_batch->hasMetricFilter(m_availableMetrics[i].second)) {
            label = "* " + label;
        }
        m_metricCombo->setItemText(i, label);
    }
}

void BatchFilterDialog::updateLabels() {
    if (!m_batch) return;
    int count = m_batch->count();
    int included = 0;
    int manualExcluded = 0;
    int filterExcluded = 0;
    for (int i = 0; i < count; ++i) {
        bool manual = m_batch->isFrameManuallySelected(i);
        bool effective = m_batch->isFrameSelected(i);
        if (effective) {
            included++;
        } else if (!manual) {
            manualExcluded++;
        } else {
            filterExcluded++;
        }
    }

    QStringList details;
    if (manualExcluded > 0) details << QString("%1 unchecked").arg(manualExcluded);
    if (filterExcluded > 0) details << QString("%1 filtered").arg(filterExcluded);

    if (details.isEmpty()) {
        m_summaryLabel->setText(QString("Included: %1 / %2 frames").arg(included).arg(count));
    } else {
        m_summaryLabel->setText(QString("Included: %1 / %2 frames (%3)")
                                    .arg(included).arg(count).arg(details.join(", ")));
    }
}

} // namespace blastro
