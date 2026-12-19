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

#include "ui/RangeMaskDialog.h"
#include "ui/WorkspaceArea.h"
#include "ui/WorkspaceImageWindow.h"
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QFormLayout>
#include <QGroupBox>
#include <QLabel>
#include <QPushButton>
#include <QMessageBox>
#include <QPainter>
#include <QStandardItemModel>
#include <QSignalBlocker>
#include <cmath>
#include <algorithm>

namespace blastro {

// ── RangeHistogramWidget ──────────────────────────────────────────────────────

RangeHistogramWidget::RangeHistogramWidget(QWidget* parent)
    : QWidget(parent) {
    setMinimumHeight(72);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
}

void RangeHistogramWidget::setHistogram(const std::vector<int>& bins) {
    m_bins = bins;
    update();
}

void RangeHistogramWidget::setRangeParams(float lower, float upper, float fuzziness, bool isHue, bool invert) {
    m_lower = std::clamp(lower, 0.0f, 1.0f);
    m_upper = std::clamp(upper, 0.0f, 1.0f);
    m_fuzziness = std::clamp(fuzziness, 0.0f, 1.0f);
    m_isHue = isHue;
    m_invert = invert;
    update();
}

void RangeHistogramWidget::paintEvent(QPaintEvent* /*event*/) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

    const QRect r = rect().adjusted(1, 1, -1, -1);
    p.fillRect(r, QColor("#181818"));

    // Hue color bar along bottom when quantity == Hue
    const int hueBarH = m_isHue ? 8 : 0;
    const QRect plotRect = r.adjusted(0, 0, 0, -hueBarH);

    if (m_isHue && plotRect.width() > 0) {
        for (int x = 0; x < plotRect.width(); ++x) {
            float h = static_cast<float>(x) / std::max(1, plotRect.width() - 1);
            QColor c = QColor::fromHsvF(h, 0.9f, 0.9f);
            p.setPen(c);
            p.drawLine(r.left() + x, plotRect.bottom() + 1, r.left() + x, r.bottom());
        }
    }

    // Draw log-scaled histogram
    if (!m_bins.empty() && plotRect.width() > 2 && plotRect.height() > 2) {
        int maxCount = 0;
        for (int c : m_bins) maxCount = std::max(maxCount, c);
        if (maxCount > 0) {
            const double logMax = std::log1p(static_cast<double>(maxCount));
            const int nBins = static_cast<int>(m_bins.size());
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(110, 160, 210, 150));
            for (int x = 0; x < plotRect.width(); ++x) {
                int binIdx = std::clamp(static_cast<int>((static_cast<double>(x) / plotRect.width()) * nBins), 0, nBins - 1);
                double frac = std::log1p(static_cast<double>(m_bins[binIdx])) / logMax;
                int barH = static_cast<int>(std::round(frac * (plotRect.height() - 2)));
                if (barH > 0) {
                    p.drawRect(plotRect.left() + x, plotRect.bottom() - barH, 1, barH);
                }
            }
        }
    }

    // Draw range transfer curve overlay (shows effective mask weight across [0, 1])
    if (plotRect.width() > 2 && plotRect.height() > 2) {
        float lo = m_lower;
        float hi = m_upper;
        if (!m_isHue && lo > hi) std::swap(lo, hi);

        QPolygonF curve;
        curve.reserve(plotRect.width());
        for (int x = 0; x < plotRect.width(); ++x) {
            float q = static_cast<float>(x) / std::max(1, plotRect.width() - 1);
            float dist = 0.0f;
            if (!m_isHue) {
                if (q < lo) dist = lo - q;
                else if (q > hi) dist = q - hi;
            } else {
                bool inside = (lo <= hi) ? (q >= lo && q <= hi) : (q >= lo || q <= hi);
                if (!inside) {
                    float dLo = std::abs(q - lo);
                    dLo = std::min(dLo, 1.0f - dLo);
                    float dHi = std::abs(q - hi);
                    dHi = std::min(dHi, 1.0f - dHi);
                    dist = std::min(dLo, dHi);
                }
            }
            float m = 0.0f;
            if (dist <= 0.0f) {
                m = 1.0f;
            } else if (m_fuzziness > 1e-6f && dist < m_fuzziness) {
                float t = 1.0f - dist / m_fuzziness;
                m = t * t * (3.0f - 2.0f * t);
            }
            if (m_invert) m = 1.0f - m;

            // Shade protected area lightly in red
            if (m < 0.999f) {
                int alpha = static_cast<int>((1.0f - m) * 70.0f);
                p.setPen(QColor(220, 50, 50, alpha));
                p.drawLine(plotRect.left() + x, plotRect.top(), plotRect.left() + x, plotRect.bottom());
            }

            float py = plotRect.bottom() - m * (plotRect.height() - 4) - 2.0f;
            curve.append(QPointF(plotRect.left() + x, py));
        }

        p.setPen(QPen(QColor("#f5c542"), 1.5));
        p.drawPolyline(curve);

        // Vertical limit markers
        int xLo = plotRect.left() + static_cast<int>(std::round(m_lower * (plotRect.width() - 1)));
        int xHi = plotRect.left() + static_cast<int>(std::round(m_upper * (plotRect.width() - 1)));
        p.setPen(QPen(QColor("#00bcd4"), 1, Qt::DashLine));
        p.drawLine(xLo, plotRect.top(), xLo, plotRect.bottom());
        p.drawLine(xHi, plotRect.top(), xHi, plotRect.bottom());
    }

    p.setPen(QColor("#444"));
    p.setBrush(Qt::NoBrush);
    p.drawRect(r);
}

// ── RangeMaskDialog ───────────────────────────────────────────────────────────

RangeMaskDialog::RangeMaskDialog(WorkspaceRegistry& workspace, QWidget* parent)
    : AlgorithmDialog(workspace, parent) {
    setWindowTitle("Range Mask");
    resize(420, 500);

    QVBoxLayout* mainLayout = new QVBoxLayout(this);
    mainLayout->setSpacing(10);
    mainLayout->setContentsMargins(12, 12, 12, 12);

    // 1. Source & Output
    QGroupBox* ioGroup = new QGroupBox("Target & Output", this);
    QFormLayout* ioForm = new QFormLayout(ioGroup);

    m_sourceCombo = new QComboBox(this);
    m_sourceCombo->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    ioForm->addRow("Source Image:", m_sourceCombo);

    m_outputEdit = new QLineEdit(this);
    m_outputEdit->setPlaceholderText("<source>_mask");
    ioForm->addRow("Output Mask:", m_outputEdit);

    mainLayout->addWidget(ioGroup);

    // 2. Quantity & Histogram
    QGroupBox* qtyGroup = new QGroupBox("Selection Quantity", this);
    QVBoxLayout* qtyLayout = new QVBoxLayout(qtyGroup);

    QFormLayout* qtyForm = new QFormLayout();
    m_quantityCombo = new QComboBox(this);
    m_quantityCombo->addItem("Luminance (Rec.709)", "luminance");
    m_quantityCombo->addItem("Lightness (CIE L*)", "lightness");
    m_quantityCombo->addItem("Saturation (HSV)", "saturation");
    m_quantityCombo->addItem("Chroma (Max - Min)", "chroma");
    m_quantityCombo->addItem("Hue (0°–360°, wrap-around)", "hue");
    m_quantityCombo->addItem("Red Channel", "red");
    m_quantityCombo->addItem("Green Channel", "green");
    m_quantityCombo->addItem("Blue Channel", "blue");
    m_quantityCombo->addItem("Local Gradient (Edges)", "gradient");
    m_quantityCombo->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    qtyForm->addRow("Quantity:", m_quantityCombo);
    qtyLayout->addLayout(qtyForm);

    m_histWidget = new RangeHistogramWidget(this);
    qtyLayout->addWidget(m_histWidget);

    mainLayout->addWidget(qtyGroup);

    // 3. Range Parameters
    QGroupBox* paramGroup = new QGroupBox("Range & Feathering", this);
    QFormLayout* paramForm = new QFormLayout(paramGroup);

    auto makeSliderRow = [this](QSlider*& slider, QDoubleSpinBox*& spin,
                                double minV, double maxV, double defV, int decimals, int scale) -> QWidget* {
        QWidget* row = new QWidget(this);
        QHBoxLayout* hl = new QHBoxLayout(row);
        hl->setContentsMargins(0, 0, 0, 0);
        hl->setSpacing(6);

        slider = new QSlider(Qt::Horizontal, row);
        slider->setRange(static_cast<int>(std::round(minV * scale)), static_cast<int>(std::round(maxV * scale)));
        slider->setValue(static_cast<int>(std::round(defV * scale)));

        spin = new QDoubleSpinBox(row);
        spin->setRange(minV, maxV);
        spin->setDecimals(decimals);
        spin->setSingleStep(1.0 / std::pow(10.0, std::min(decimals, 2)));
        spin->setValue(defV);
        spin->setMinimumWidth(75);

        hl->addWidget(slider, 1);
        hl->addWidget(spin);

        connect(slider, &QSlider::valueChanged, this, [this, spin, scale](int v) {
            QSignalBlocker blk(spin);
            spin->setValue(static_cast<double>(v) / scale);
            updateHistogramDisplay();
            schedulePreview();
        });
        connect(spin, qOverload<double>(&QDoubleSpinBox::valueChanged), this, [this, slider, scale](double v) {
            QSignalBlocker blk(slider);
            slider->setValue(static_cast<int>(std::round(v * scale)));
            updateHistogramDisplay();
            schedulePreview();
        });
        return row;
    };

    paramForm->addRow("Lower Limit:", makeSliderRow(m_lowerSlider, m_lowerSpin, 0.0, 1.0, 0.15, 3, 1000));
    paramForm->addRow("Upper Limit:", makeSliderRow(m_upperSlider, m_upperSpin, 0.0, 1.0, 1.0, 3, 1000));
    paramForm->addRow("Fuzziness:", makeSliderRow(m_fuzzSlider, m_fuzzSpin, 0.0, 1.0, 0.05, 3, 1000));
    paramForm->addRow("Smoothness (σ px):", makeSliderRow(m_smoothSlider, m_smoothSpin, 0.0, 50.0, 2.0, 1, 10));

    QHBoxLayout* checksRow = new QHBoxLayout();
    m_screeningChk = new QCheckBox("Screening", this);
    m_screeningChk->setToolTip("Multiply range mask by the selected quantity value.");
    m_invertChk = new QCheckBox("Invert Mask", this);
    m_invertChk->setToolTip("Invert generated mask (1 - mask).");
    checksRow->addWidget(m_screeningChk);
    checksRow->addWidget(m_invertChk);
    checksRow->addStretch(1);
    paramForm->addRow("", checksRow);

    m_applyAsMaskChk = new QCheckBox("Apply as mask to source image", this);
    m_applyAsMaskChk->setChecked(true);
    paramForm->addRow("", m_applyAsMaskChk);

    mainLayout->addWidget(paramGroup);

    // 4. Live Preview Controls
    QGroupBox* prevGroup = new QGroupBox("Live Preview", this);
    QHBoxLayout* prevLayout = new QHBoxLayout(prevGroup);

    m_previewChk = new QCheckBox("Show Preview", this);
    m_previewModeCombo = new QComboBox(this);
    m_previewModeCombo->addItem("Red Overlay on Image", "overlay");
    m_previewModeCombo->addItem("Grayscale Mask", "grayscale");
    m_previewModeCombo->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);

    prevLayout->addWidget(m_previewChk);
    prevLayout->addWidget(m_previewModeCombo, 1);

    mainLayout->addWidget(prevGroup);
    mainLayout->addStretch(1);

    // 5. Bottom Button Row (PresetBar attaches at index 0)
    QHBoxLayout* btnLayout = new QHBoxLayout();
    btnLayout->addStretch(1);

    QPushButton* resetBtn = new QPushButton("Reset", this);
    QPushButton* applyBtn = new QPushButton("Create Mask", this);
    applyBtn->setObjectName("primaryButton");
    btnLayout->addWidget(resetBtn);
    btnLayout->addWidget(applyBtn);
    mainLayout->addLayout(btnLayout);

    // Preview debounce timer
    m_previewTimer = new QTimer(this);
    m_previewTimer->setSingleShot(true);
    m_previewTimer->setInterval(60);
    connect(m_previewTimer, &QTimer::timeout, this, &RangeMaskDialog::updatePreview);

    // Connections
    connect(m_sourceCombo, &QComboBox::currentTextChanged, this, &RangeMaskDialog::onSourceChanged);
    connect(m_outputEdit, &QLineEdit::textEdited, this, [this]() {
        m_userEditedOutputName = !m_outputEdit->text().trimmed().isEmpty();
    });
    connect(m_quantityCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, &RangeMaskDialog::onQuantityChanged);
    connect(m_screeningChk, &QCheckBox::toggled, this, [this]() { schedulePreview(); });
    connect(m_invertChk, &QCheckBox::toggled, this, [this]() {
        updateHistogramDisplay();
        schedulePreview();
    });
    connect(m_previewChk, &QCheckBox::toggled, this, [this](bool checked) {
        if (checked) {
            updatePreview();
        } else {
            clearPreview();
        }
    });
    connect(m_previewModeCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this]() {
        if (m_previewChk->isChecked()) {
            updatePreview();
        }
    });
    connect(resetBtn, &QPushButton::clicked, this, &RangeMaskDialog::onResetClicked);
    connect(applyBtn, &QPushButton::clicked, this, &RangeMaskDialog::onApplyClicked);

    refreshWorkspaceElements();
    updateHistogramDisplay();
}

RangeMaskDialog::~RangeMaskDialog() {
    clearPreview();
}

void RangeMaskDialog::hideEvent(QHideEvent* event) {
    clearPreview();
    AlgorithmDialog::hideEvent(event);
}

void RangeMaskDialog::refreshWorkspaceElements() {
    QSignalBlocker blk(m_sourceCombo);
    QString prev = m_sourceCombo->currentText();
    m_sourceCombo->clear();

    QString activeName;
    if (auto* win = getActiveImageWindow()) {
        activeName = win->name();
    }

    for (const auto& name : m_workspace.elementNames()) {
        WorkspaceElement elem = m_workspace.getElement(name);
        if (std::holds_alternative<GrayscaleImagePtr>(elem) || std::holds_alternative<RGBImagePtr>(elem)) {
            m_sourceCombo->addItem(QString::fromStdString(name));
        }
    }

    if (!prev.isEmpty() && m_sourceCombo->findText(prev) >= 0) {
        m_sourceCombo->setCurrentText(prev);
    } else if (!activeName.isEmpty() && m_sourceCombo->findText(activeName) >= 0) {
        m_sourceCombo->setCurrentText(activeName);
    } else if (m_sourceCombo->count() > 0) {
        m_sourceCombo->setCurrentIndex(0);
    }

    updateDefaultOutputName();
    updateQuantityAvailability();
    if (m_sourceCombo->count() > 0) {
        auto qty = RangeMaskAlgorithm::parseQuantity(m_quantityCombo->currentData().toString().toStdString());
        ensureQuantityCache(m_sourceCombo->currentText().toStdString(), qty);
        updateHistogramDisplay();
        if (m_previewChk->isChecked()) {
            schedulePreview();
        }
    }
}

void RangeMaskDialog::updateDefaultOutputName() {
    if (!m_userEditedOutputName) {
        QString src = m_sourceCombo->currentText();
        m_outputEdit->setText(src.isEmpty() ? "" : (src + "_mask"));
    }
}

void RangeMaskDialog::updateQuantityAvailability() {
    bool isRGB = false;
    std::string srcName = m_sourceCombo->currentText().toStdString();
    if (!srcName.empty() && m_workspace.contains(srcName)) {
        WorkspaceElement elem = m_workspace.getElement(srcName);
        isRGB = std::holds_alternative<RGBImagePtr>(elem);
    }

    if (auto* model = qobject_cast<QStandardItemModel*>(m_quantityCombo->model())) {
        for (int i = 0; i < m_quantityCombo->count(); ++i) {
            auto qty = RangeMaskAlgorithm::parseQuantity(m_quantityCombo->itemData(i).toString().toStdString());
            bool enable = isRGB || !RangeMaskAlgorithm::isRgbOnlyQuantity(qty);
            if (auto* item = model->item(i)) {
                item->setEnabled(enable);
            }
        }
    }

    // If current selection is RGB-only on a grayscale image, fall back to Luminance
    auto curQty = RangeMaskAlgorithm::parseQuantity(m_quantityCombo->currentData().toString().toStdString());
    if (!isRGB && RangeMaskAlgorithm::isRgbOnlyQuantity(curQty)) {
        QSignalBlocker blk(m_quantityCombo);
        m_quantityCombo->setCurrentIndex(0);
    }
}

void RangeMaskDialog::onSourceChanged() {
    clearPreview();
    m_userEditedOutputName = false;
    updateDefaultOutputName();
    updateQuantityAvailability();
    auto qty = RangeMaskAlgorithm::parseQuantity(m_quantityCombo->currentData().toString().toStdString());
    ensureQuantityCache(m_sourceCombo->currentText().toStdString(), qty);
    updateHistogramDisplay();
    if (m_previewChk->isChecked()) {
        schedulePreview();
    }
}

void RangeMaskDialog::onQuantityChanged() {
    auto qty = RangeMaskAlgorithm::parseQuantity(m_quantityCombo->currentData().toString().toStdString());
    ensureQuantityCache(m_sourceCombo->currentText().toStdString(), qty);
    updateHistogramDisplay();
    if (m_previewChk->isChecked()) {
        schedulePreview();
    }
}

bool RangeMaskDialog::ensureQuantityCache(const std::string& sourceName, RangeMaskAlgorithm::Quantity qty) {
    if (sourceName.empty() || !m_workspace.contains(sourceName)) {
        m_cachedQuantityBuf.reset();
        m_cachedHistogram.clear();
        m_cachedSourceName.clear();
        m_cachedImagePtr = nullptr;
        return false;
    }

    WorkspaceElement elem = m_workspace.getElement(sourceName);
    ImageVariant var;
    const void* rawPtr = nullptr;
    if (std::holds_alternative<GrayscaleImagePtr>(elem)) {
        auto g = std::get<GrayscaleImagePtr>(elem);
        var = g;
        rawPtr = g.get();
    } else if (std::holds_alternative<RGBImagePtr>(elem)) {
        auto rgb = std::get<RGBImagePtr>(elem);
        var = rgb;
        rawPtr = rgb.get();
    } else {
        return false;
    }

    if (m_cachedQuantityBuf && m_cachedSourceName == sourceName &&
        m_cachedImagePtr == rawPtr && m_cachedQuantity == qty) {
        return true;
    }

    m_cachedQuantityBuf = RangeMaskAlgorithm::computeQuantityBuffer(var, qty);
    m_cachedSourceName = sourceName;
    m_cachedImagePtr = rawPtr;
    m_cachedQuantity = qty;

    // Build 256-bin histogram for the histogram strip
    m_cachedHistogram.assign(256, 0);
    if (m_cachedQuantityBuf) {
        const float* data = m_cachedQuantityBuf->data();
        const size_t total = static_cast<size_t>(m_cachedQuantityBuf->width()) *
                             static_cast<size_t>(m_cachedQuantityBuf->height());
        const size_t step = std::max<size_t>(1, total / 200000);
        for (size_t i = 0; i < total; i += step) {
            float v = data[i];
            if (std::isfinite(v)) {
                int bin = std::clamp(static_cast<int>(v * 255.0f), 0, 255);
                m_cachedHistogram[bin]++;
            }
        }
    }
    return m_cachedQuantityBuf != nullptr;
}

void RangeMaskDialog::updateHistogramDisplay() {
    auto p = currentParams();
    m_histWidget->setHistogram(m_cachedHistogram);
    m_histWidget->setRangeParams(p.lowerLimit, p.upperLimit, p.fuzziness,
                                 p.quantity == RangeMaskAlgorithm::Quantity::Hue, p.invert);
}

RangeMaskAlgorithm::Params RangeMaskDialog::currentParams() const {
    RangeMaskAlgorithm::Params p;
    p.quantity   = RangeMaskAlgorithm::parseQuantity(m_quantityCombo->currentData().toString().toStdString());
    p.lowerLimit = static_cast<float>(m_lowerSpin->value());
    p.upperLimit = static_cast<float>(m_upperSpin->value());
    p.fuzziness  = static_cast<float>(m_fuzzSpin->value());
    p.smoothness = static_cast<float>(m_smoothSpin->value());
    p.screening  = m_screeningChk->isChecked();
    p.invert     = m_invertChk->isChecked();
    return p;
}

void RangeMaskDialog::schedulePreview() {
    if (m_previewChk->isChecked()) {
        m_previewTimer->start();
    }
}

void RangeMaskDialog::updatePreview() {
    if (!m_previewChk->isChecked()) return;

    const std::string srcName = m_sourceCombo->currentText().toStdString();
    if (srcName.empty()) return;

    WorkspaceArea* wsArea = findWorkspaceArea();
    if (!wsArea) return;
    WorkspaceImageWindow* win = wsArea->getImageWindow(QString::fromStdString(srcName));
    if (!win) return;

    auto p = currentParams();
    if (!ensureQuantityCache(srcName, p.quantity)) return;

    ImageBufferPtr maskBuf = RangeMaskAlgorithm::evaluateRangeMask(m_cachedQuantityBuf, p);
    if (!maskBuf) return;
    auto maskImg = std::make_shared<GrayscaleImage>(maskBuf);

    // Clear previous tracked window if different
    QMdiSubWindow* targetSub = qobject_cast<QMdiSubWindow*>(win->parentWidget());
    if (m_trackedSub && m_trackedSub != targetSub) {
        clearPreview();
    }
    m_trackedSub = targetSub;

    const QString mode = m_previewModeCombo->currentData().toString();
    if (mode == "grayscale") {
        if (win->imageView()) {
            win->imageView()->clearPreviewMaskOverlay();
        }
        win->setPreviewImage(ImageVariant(maskImg), /*applyMask=*/false);
    } else {
        if (win->imageView() && win->imageView()->hasPreviewImage()) {
            win->imageView()->clearPreviewImage();
        }
        win->setPreviewMaskOverlay(maskImg);
    }
}

bool RangeMaskDialog::hasActivePreview() const {
    return m_previewChk && m_previewChk->isChecked() && m_trackedSub != nullptr;
}

void RangeMaskDialog::clearPreview() {
    if (m_previewTimer) m_previewTimer->stop();
    if (m_trackedSub) {
        if (auto* win = qobject_cast<WorkspaceImageWindow*>(m_trackedSub->widget())) {
            win->restoreOriginalImage();
        }
        m_trackedSub = nullptr;
    }
    if (m_previewChk && m_previewChk->isChecked()) {
        QSignalBlocker blk(m_previewChk);
        m_previewChk->setChecked(false);
    }
}

QMdiSubWindow* RangeMaskDialog::getTargetWindow() const {
    return m_trackedSub;
}

void RangeMaskDialog::onResetClicked() {
    m_quantityCombo->setCurrentIndex(0);
    m_lowerSpin->setValue(0.15);
    m_upperSpin->setValue(1.0);
    m_fuzzSpin->setValue(0.05);
    m_smoothSpin->setValue(2.0);
    m_screeningChk->setChecked(false);
    m_invertChk->setChecked(false);
    m_applyAsMaskChk->setChecked(true);
    updateHistogramDisplay();
    schedulePreview();
}

void RangeMaskDialog::onApplyClicked() {
    const std::string srcName = m_sourceCombo->currentText().toStdString();
    if (srcName.empty() || !m_workspace.contains(srcName)) {
        QMessageBox::warning(this, "Range Mask", "Please select a valid source image.");
        return;
    }

    clearPreview();
    emit algorithmExecuted("RangeMask", getConfig());
}

std::map<std::string, std::string> RangeMaskDialog::getConfig() const {
    std::map<std::string, std::string> cfg;
    const std::string srcName = m_sourceCombo->currentText().toStdString();
    std::string outName = m_outputEdit->text().trimmed().toStdString();
    if (outName.empty() && !srcName.empty()) {
        outName = srcName + "_mask";
    }
    cfg["input_name"]    = srcName;
    cfg["output_name"]   = outName;
    cfg["quantity"]      = m_quantityCombo->currentData().toString().toStdString();
    cfg["lower_limit"]   = std::to_string(m_lowerSpin->value());
    cfg["upper_limit"]   = std::to_string(m_upperSpin->value());
    cfg["fuzziness"]     = std::to_string(m_fuzzSpin->value());
    cfg["smoothness"]    = std::to_string(m_smoothSpin->value());
    cfg["screening"]     = m_screeningChk->isChecked() ? "true" : "false";
    cfg["invert"]        = m_invertChk->isChecked() ? "true" : "false";
    cfg["apply_as_mask"] = m_applyAsMaskChk->isChecked() ? "true" : "false";
    return cfg;
}

QJsonObject RangeMaskDialog::serializeState() const {
    QJsonObject obj;
    obj["quantity"]      = m_quantityCombo->currentData().toString();
    obj["lower_limit"]   = m_lowerSpin->value();
    obj["upper_limit"]   = m_upperSpin->value();
    obj["fuzziness"]     = m_fuzzSpin->value();
    obj["smoothness"]    = m_smoothSpin->value();
    obj["screening"]     = m_screeningChk->isChecked();
    obj["invert"]        = m_invertChk->isChecked();
    obj["apply_as_mask"] = m_applyAsMaskChk->isChecked();
    obj["preview_mode"]  = m_previewModeCombo->currentData().toString();
    return obj;
}

void RangeMaskDialog::restoreState(const QJsonObject& obj) {
    if (obj.contains("quantity")) {
        int idx = m_quantityCombo->findData(obj["quantity"].toString());
        if (idx >= 0) m_quantityCombo->setCurrentIndex(idx);
    }
    if (obj.contains("lower_limit"))   m_lowerSpin->setValue(obj["lower_limit"].toDouble());
    if (obj.contains("upper_limit"))   m_upperSpin->setValue(obj["upper_limit"].toDouble());
    if (obj.contains("fuzziness"))     m_fuzzSpin->setValue(obj["fuzziness"].toDouble());
    if (obj.contains("smoothness"))    m_smoothSpin->setValue(obj["smoothness"].toDouble());
    if (obj.contains("screening"))     m_screeningChk->setChecked(obj["screening"].toBool());
    if (obj.contains("invert"))        m_invertChk->setChecked(obj["invert"].toBool());
    if (obj.contains("apply_as_mask")) m_applyAsMaskChk->setChecked(obj["apply_as_mask"].toBool());
    if (obj.contains("preview_mode")) {
        int idx = m_previewModeCombo->findData(obj["preview_mode"].toString());
        if (idx >= 0) m_previewModeCombo->setCurrentIndex(idx);
    }
    updateHistogramDisplay();
}

} // namespace blastro
