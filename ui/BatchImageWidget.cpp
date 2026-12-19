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

#include "BatchImageWidget.h"
#include "BatchFilterDialog.h"
#include "algorithms/StarFinder.h"
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QColor>

namespace blastro {

BatchImageWidget::BatchImageWidget(ImageBatchPtr batch, QWidget* parent)
    : QWidget(parent),
      m_batch(batch),
      m_currentIndex(0),
      m_imageView(new ImageView(this)),
      m_comboBox(new QComboBox(this)),
      m_spinBox(new QSpinBox(this)),
      m_prevBtn(new QPushButton("<", this)),
      m_nextBtn(new QPushButton(">", this)),
      m_checkBox(new QCheckBox(this)),
      m_infoLabel(new QLabel(this)),
      m_bottomBar(new QWidget(this)),
      m_showStarsCheck(new QCheckBox("Stars", this)),
      m_showConstCheck(new QCheckBox("Constellations", this)),
      m_dxLabel(new QLabel("dx: -", this)),
      m_dyLabel(new QLabel("dy: -", this)),
      m_thetaLabel(new QLabel("θ: -", this)),
      m_starsLabel(new QLabel("Stars: -", this)),
      m_filterBtn(new QPushButton("Filters", this)),
      m_firstLoad(true) {
      
    // Enable keyboard focus so arrow keys and spacebar function correctly
    setFocusPolicy(Qt::StrongFocus);
      
    QVBoxLayout* mainLayout = new QVBoxLayout(this);
    mainLayout->setContentsMargins(0, 0, 0, 0);
    mainLayout->setSpacing(0);
    
    // Add image view
    mainLayout->addWidget(m_imageView, 1);
    
    // Setup controls layout (Navigation bar)
    QWidget* controlsWidget = new QWidget(this);
    controlsWidget->setStyleSheet("background-color: #2a2a2a; color: #ffffff; border-top: 1px solid #333;");
    QHBoxLayout* controlsLayout = new QHBoxLayout(controlsWidget);
    controlsLayout->setContentsMargins(10, 5, 10, 5);
    controlsLayout->setSpacing(8);
    
    m_infoLabel->setText(QString("Frame: %1 / %2").arg(m_currentIndex + 1).arg(m_batch->count()));
    m_infoLabel->setStyleSheet("font-weight: bold; font-family: monospace; font-size: 11px; min-width: 100px;");
    
    // Configure ComboBox showing the true file name
    m_comboBox->setStyleSheet(
        "QComboBox { background-color: #3a3a3a; color: #fff; border: 1px solid #555; padding: 2px 5px; min-width: 250px; font-size: 11px; height: 20px; max-height: 20px; min-height: 20px; }"
        "QComboBox QAbstractItemView { background-color: #3a3a3a; color: #fff; selection-background-color: #007acc; }"
    );
    updateComboBoxItems();
    
    // Configure SpinBox and hide its default vertical arrows
    m_spinBox->setRange(1, m_batch->count());
    m_spinBox->setValue(1);
    m_spinBox->setButtonSymbols(QAbstractSpinBox::NoButtons);
    m_spinBox->setAlignment(Qt::AlignCenter);
    m_spinBox->setStyleSheet(
        "QSpinBox { background-color: #3a3a3a; color: #fff; border: 1px solid #555; padding: 0px 2px; width: 35px; "
        "font-weight: bold; font-family: monospace; font-size: 11px; "
        "height: 20px; min-height: 20px; max-height: 20px; }"
    );
    
    // Navigation buttons styling - Locked to exactly 20px height
    QString btnStyle = 
        "QPushButton { background-color: #3a3a3a; color: #fff; border: 1px solid #555; padding: 0px 8px; font-weight: bold; "
        "min-width: 20px; font-size: 11px; height: 20px; min-height: 20px; max-height: 20px; }"
        "QPushButton:hover { background-color: #4a4a4a; }"
        "QPushButton:pressed { background-color: #007acc; }";
    m_prevBtn->setStyleSheet(btnStyle);
    m_nextBtn->setStyleSheet(btnStyle);
    
    // CheckBox styling
    m_checkBox->setStyleSheet("QCheckBox { color: #fff; font-size: 11px; height: 20px; min-height: 20px; max-height: 20px; }");
    
    // Layout elements
    controlsLayout->addWidget(m_infoLabel);
    controlsLayout->addWidget(m_comboBox, 1); // Expand combo box to occupy space
    
    // Navigation group (button + spinbox + button)
    QHBoxLayout* navLayout = new QHBoxLayout();
    navLayout->setSpacing(2);
    navLayout->setContentsMargins(0, 0, 0, 0);
    navLayout->addWidget(m_prevBtn);
    navLayout->addWidget(m_spinBox);
    navLayout->addWidget(m_nextBtn);
    controlsLayout->addLayout(navLayout);
    
    controlsLayout->addWidget(m_checkBox);
    
    mainLayout->addWidget(m_bottomBar);
    mainLayout->addWidget(controlsWidget);

    // Setup Bottom Registration Bar
    m_bottomBar->setStyleSheet("background-color: #202020; color: #aaa; border-top: 1px solid #333; font-family: monospace; font-size: 11px;");
    QHBoxLayout* bottomLayout = new QHBoxLayout(m_bottomBar);
    bottomLayout->setContentsMargins(10, 4, 10, 4);
    bottomLayout->setSpacing(12);

    // Decoration toggles
    m_showStarsCheck->setStyleSheet("QCheckBox { color: #aaa; font-weight: bold; }");
    m_showConstCheck->setStyleSheet("QCheckBox { color: #aaa; font-weight: bold; }");
    bottomLayout->addWidget(m_showStarsCheck);
    bottomLayout->addWidget(m_showConstCheck);

    // Separator line
    QFrame* sep1 = new QFrame(this);
    sep1->setFrameShape(QFrame::VLine);
    sep1->setFrameShadow(QFrame::Sunken);
    sep1->setStyleSheet("color: #444;");
    bottomLayout->addWidget(sep1);

    // Parameter readouts
    QString labelStyle = "font-weight: bold; min-width: 60px;";
    m_dxLabel->setStyleSheet(labelStyle);
    m_dyLabel->setStyleSheet(labelStyle);
    m_thetaLabel->setStyleSheet(labelStyle);
    m_starsLabel->setStyleSheet(labelStyle);

    bottomLayout->addWidget(m_dxLabel);
    bottomLayout->addWidget(m_dyLabel);
    bottomLayout->addWidget(m_thetaLabel);
    bottomLayout->addWidget(m_starsLabel);

    // Add stretch spacer
    bottomLayout->addStretch(1);

    // Filter button
    m_filterBtn->setStyleSheet(
        "QPushButton { background-color: #007acc; color: #fff; border: 1px solid #005a9e; padding: 2px 10px; font-weight: bold; border-radius: 3px; font-size: 11px; height: 20px; }"
        "QPushButton:hover { background-color: #008be5; }"
        "QPushButton:pressed { background-color: #005a9e; }"
    );
    bottomLayout->addWidget(m_filterBtn);

    // Connect controls
    connect(m_comboBox, qOverload<int>(&QComboBox::currentIndexChanged), this, &BatchImageWidget::onIndexChanged);
    
    connect(m_spinBox, qOverload<int>(&QSpinBox::valueChanged), this, [this](int val) {
        onIndexChanged(val - 1);
    });
    
    connect(m_prevBtn, &QPushButton::clicked, this, [this]() {
        if (m_currentIndex > 0) {
            onIndexChanged(m_currentIndex - 1);
        }
    });
    
    connect(m_nextBtn, &QPushButton::clicked, this, [this]() {
        if (m_currentIndex < m_batch->count() - 1) {
            onIndexChanged(m_currentIndex + 1);
        }
    });
    
    connect(m_checkBox, &QCheckBox::toggled, this, [this](bool checked) {
        m_batch->setFrameManuallySelected(m_currentIndex, checked);
        updateSelectionDisplay();
        updateComboBoxItems();
    });

    // Connect decoration checkboxes
    connect(m_showStarsCheck, &QCheckBox::toggled, this, &BatchImageWidget::updateStarOverlay);
    connect(m_showConstCheck, &QCheckBox::toggled, this, &BatchImageWidget::updateStarOverlay);

    // Filter button logic
    connect(m_filterBtn, &QPushButton::clicked, this, [this]() {
        BatchFilterDialog* dlg = new BatchFilterDialog(m_batch, m_currentIndex, this);
        connect(dlg, &BatchFilterDialog::selectionChanged, this, [this]() {
            updateSelectionDisplay();
            updateComboBoxItems();
        });
        dlg->exec();
        dlg->deleteLater();
    });
    
    // Sync manual/generated BGE control point edits back to the shared batch points
    connect(m_imageView, &ImageView::bgeControlPointsChanged, this, [this]() {
        if (m_batch && m_batch->shareBgeControlPoints()) {
            m_batch->setBgeControlPoints(m_imageView->getBgeControlPoints(), m_currentIndex);
        }
    });

    // Initialize with the first image
    onIndexChanged(0);
}

ImageVariant BatchImageWidget::currentImage() const {
    return m_batch->getImage(m_currentIndex);
}

void BatchImageWidget::onIndexChanged(int index) {
    if (index < 0 || index >= m_batch->count()) return;
    
    m_currentIndex = index;
    
    // Block signals to prevent infinite update loops
    m_comboBox->blockSignals(true);
    m_comboBox->setCurrentIndex(index);
    m_comboBox->blockSignals(false);
    
    m_spinBox->blockSignals(true);
    m_spinBox->setValue(index + 1);
    m_spinBox->blockSignals(false);
    
    updateSelectionDisplay();
    
    m_infoLabel->setText(QString("Frame: %1 / %2").arg(m_currentIndex + 1).arg(m_batch->count()));
    
    try {
        bool wasShowingBge = m_imageView->showBgeControlPoints();
        ImageVariant img = m_batch->getImage(m_currentIndex);
        m_imageView->setImage(img, !m_firstLoad, !m_firstLoad);
        m_firstLoad = false;
        syncBgeControlPointsToView();
        if (wasShowingBge && !m_imageView->getBgeControlPoints().empty()) {
            m_imageView->setShowBgeControlPoints(true);
        }
        updateBottomBarReadout();
        updateStarOverlay();
        emit frameChanged(index);
    } catch (const std::exception& e) {
        m_infoLabel->setText(QString("Error loading frame %1: %2").arg(index + 1).arg(e.what()));
    }
}

void BatchImageWidget::keyPressEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_Left) {
        if (m_currentIndex > 0) {
            onIndexChanged(m_currentIndex - 1);
        }
        event->accept();
    } else if (event->key() == Qt::Key_Right) {
        if (m_currentIndex < m_batch->count() - 1) {
            onIndexChanged(m_currentIndex + 1);
        }
        event->accept();
    } else if (event->key() == Qt::Key_Space) {
        bool currentManual = m_batch->isFrameManuallySelected(m_currentIndex);
        m_batch->setFrameManuallySelected(m_currentIndex, !currentManual);
        
        updateSelectionDisplay();
        updateComboBoxItems();
        event->accept();
    } else {
        QWidget::keyPressEvent(event);
    }
}

void BatchImageWidget::addFrame(const std::string& name, const std::string& filepath, ImageVariant image) {
    // Add to core batch using a lambda loader that captures the preloaded image
    m_batch->addFrame(name, filepath, [image]() { return image; });
    
    // Update spinbox range
    m_spinBox->blockSignals(true);
    m_spinBox->setRange(1, m_batch->count());
    m_spinBox->blockSignals(false);
    
    // Update combobox items first so the new item exists when onIndexChanged is called
    updateComboBoxItems();
    
    // Switch to the newly added frame
    onIndexChanged(m_batch->count() - 1);
}

void BatchImageWidget::updateSelectionDisplay() {
    if (!m_batch || m_currentIndex < 0 || m_currentIndex >= m_batch->count()) return;

    bool manual = m_batch->isFrameManuallySelected(m_currentIndex);
    bool effective = m_batch->isFrameSelected(m_currentIndex);

    m_checkBox->blockSignals(true);
    m_checkBox->setChecked(manual);
    m_checkBox->setEnabled(true);
    m_checkBox->blockSignals(false);

    if (manual && !effective) {
        m_checkBox->setToolTip("Manually included, but currently excluded by an active metric filter");
    } else if (!manual) {
        m_checkBox->setToolTip("Manually excluded");
    } else {
        m_checkBox->setToolTip("Included in batch operations");
    }

    m_imageView->setFrameSelectedStatus(effective);
}

void BatchImageWidget::updateComboBoxItems() {
    m_comboBox->blockSignals(true);
    m_comboBox->clear();
    for (int i = 0; i < m_batch->count(); ++i) {
        QString name = QString::fromStdString(m_batch->frameName(i));
        bool selected = m_batch->isFrameSelected(i);
        if (!selected) {
            name = "[X] " + name;
        }
        m_comboBox->addItem(name);
        if (!selected) {
            m_comboBox->setItemData(i, QColor(180, 80, 80), Qt::ForegroundRole);
        }
    }
    m_comboBox->setCurrentIndex(m_currentIndex);
    m_comboBox->blockSignals(false);
}

void BatchImageWidget::updateBottomBarReadout() {
    if (!m_bottomBar) return;

    bool hasReg = false;
    bool hasStars = false;
    for (int i = 0; i < m_batch->count(); ++i) {
        FrameMetadata meta = m_batch->frameMetadata(i);
        if (meta.registered) {
            hasReg = true;
        }
        if (meta.starCount > 0 || !meta.stars.empty()) {
            hasStars = true;
        }
        if (hasReg && hasStars) {
            break;
        }
    }
    m_bottomBar->setVisible(hasReg || hasStars);

    if ((hasReg || hasStars) && m_currentIndex >= 0 && m_currentIndex < m_batch->count()) {
        FrameMetadata meta = m_batch->frameMetadata(m_currentIndex);
        if (meta.registered) {
            double dispDx = meta.dx;
            double dispDy = meta.dy;
            m_batch->frameMetricValue(m_currentIndex, "dx", dispDx);
            m_batch->frameMetricValue(m_currentIndex, "dy", dispDy);
            m_dxLabel->setText(QString("dx: %1").arg(dispDx, 0, 'f', 2));
            m_dyLabel->setText(QString("dy: %1").arg(dispDy, 0, 'f', 2));
            m_thetaLabel->setText(QString("θ: %1°").arg(meta.theta * 180.0 / M_PI, 0, 'f', 3));
        } else {
            m_dxLabel->setText("dx: -");
            m_dyLabel->setText("dy: -");
            m_thetaLabel->setText("θ: -");
        }
        m_starsLabel->setText(QString("Stars: %1").arg(meta.starCount));
        
        bool starsAvailable = !meta.stars.empty();
        m_showStarsCheck->setEnabled(starsAvailable);
        m_showConstCheck->setEnabled(starsAvailable);
        if (!starsAvailable) {
            m_showStarsCheck->blockSignals(true);
            m_showConstCheck->blockSignals(true);
            m_showStarsCheck->setChecked(false);
            m_showConstCheck->setChecked(false);
            m_showStarsCheck->blockSignals(false);
            m_showConstCheck->blockSignals(false);
        }
    }
}

void BatchImageWidget::updateStarOverlay() {
    if (!m_imageView) return;

    bool showStars = m_showStarsCheck->isChecked();
    bool showConst = m_showConstCheck->isChecked();

    m_imageView->setShowStars(showStars);
    m_imageView->setShowConstellations(showConst);

    if ((showStars || showConst) && m_batch && m_currentIndex >= 0 && m_currentIndex < m_batch->count()) {
        FrameMetadata meta = m_batch->frameMetadata(m_currentIndex);
        m_imageView->setStars(meta.stars);
    } else {
        m_imageView->setStars({});
    }
}

void BatchImageWidget::setBatch(ImageBatchPtr batch, bool preserveZoom) {
    if (!batch || batch->count() <= 0) return;
    m_batch = batch;
    if (m_currentIndex < 0) m_currentIndex = 0;
    if (m_currentIndex >= m_batch->count()) m_currentIndex = m_batch->count() - 1;

    m_spinBox->blockSignals(true);
    m_spinBox->setRange(1, m_batch->count());
    m_spinBox->setValue(m_currentIndex + 1);
    m_spinBox->blockSignals(false);

    updateComboBoxItems();
    updateSelectionDisplay();
    m_infoLabel->setText(QString("Frame: %1 / %2").arg(m_currentIndex + 1).arg(m_batch->count()));

    try {
        ImageVariant img = m_batch->getImage(m_currentIndex);
        m_imageView->setImage(img, true, preserveZoom);
        m_firstLoad = false;
        syncBgeControlPointsToView();
        updateBottomBarReadout();
        updateStarOverlay();
        emit frameChanged(m_currentIndex);
    } catch (const std::exception& e) {
        m_infoLabel->setText(QString("Error loading frame %1: %2").arg(m_currentIndex + 1).arg(e.what()));
    }
}

void BatchImageWidget::syncBgeControlPointsToView() {
    if (!m_batch || !m_imageView) return;
    if (m_batch->shareBgeControlPoints()) {
        auto pts = m_batch->bgeControlPointsForFrame(m_currentIndex);
        m_imageView->setBgeControlPoints(pts, /*notify=*/false);
    }
}

void BatchImageWidget::notifyBatchUpdated() {
    updateComboBoxItems();
    updateBottomBarReadout();
    onIndexChanged(m_currentIndex);
}

void BatchImageWidget::setCurrentIndex(int index) {
    onIndexChanged(index);
}

} // namespace blastro
