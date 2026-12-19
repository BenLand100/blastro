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

class LeftElideDelegate : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;
protected:
    void initStyleOption(QStyleOptionViewItem* option, const QModelIndex& index) const override {
        QStyledItemDelegate::initStyleOption(option, index);
        option->textElideMode = Qt::ElideLeft;
    }
};

PreprocessingWizardDialog::PreprocessingWizardDialog(WorkspaceRegistry& workspace, QWidget* parent)
    : QDialog(parent),
      m_workspace(workspace),
      m_tabs(new QTabWidget(this)),
      m_filesTable(new QTableWidget(this)),
      m_addFilesBtn(new QPushButton("Add Files", this)),
      m_addDirBtn(new QPushButton("Add Directories", this)),
      m_removeBtn(new QPushButton("Remove Selected", this)),
      m_clearBtn(new QPushButton("Clear All", this)),
      // Output Settings
      m_processDirLabel(new QLabel(this)),
      m_clearCacheBtn(new QPushButton("Clear Cache", this)),
      m_outPrefixEdit(new QLineEdit(this)),
      m_useCacheChk(new QCheckBox("Use stage cache (reuse unchanged steps)", this)),
      m_keepIntermediateChk(new QCheckBox("Keep intermediate files", this)),
      m_overwriteMastersChk(new QCheckBox("Overwrite existing master frames", this)),
      m_openCalibStacksChk(new QCheckBox("Open calibration stacks in workspace", this)),
      m_openLightMastersChk(new QCheckBox("Open light masters in workspace", this)),
      // Grouping
      m_strictDarkChk(new QCheckBox(this)),
      m_expToleranceSpin(new QDoubleSpinBox(this)),
      m_cosmeticCorrectionChk(new QCheckBox("Dark Cosmetic Correction (Hot/Cold Pixels)", this)),
      m_cosmeticHotSigmaSpin(new QDoubleSpinBox(this)),
      m_cosmeticColdSigmaSpin(new QDoubleSpinBox(this)),
      m_debayerChk(new QCheckBox("Debayer raw lights (OSC)", this)),
      m_bayerPatternCombo(new QComboBox(this)),
      m_debayerMethodCombo(new QComboBox(this)),
      // Bias/Dark Stacking
      m_biasDarkStackMethodCombo(new QComboBox(this)),
      m_biasDarkRejectionCombo(new QComboBox(this)),
      m_biasDarkSigmaLowSpin(new QDoubleSpinBox(this)),
      m_biasDarkSigmaHighSpin(new QDoubleSpinBox(this)),
      m_biasDarkScaleAdditiveChk(new QCheckBox(this)),
      m_biasDarkScaleMultiplicativeChk(new QCheckBox(this)),
      // Flat Stacking
      m_flatStackMethodCombo(new QComboBox(this)),
      m_flatRejectionCombo(new QComboBox(this)),
      m_flatSigmaLowSpin(new QDoubleSpinBox(this)),
      m_flatSigmaHighSpin(new QDoubleSpinBox(this)),
      m_flatScaleAdditiveChk(new QCheckBox(this)),
      m_flatScaleMultiplicativeChk(new QCheckBox(this)),
      // Registration
      m_starMinSnrSpin(new QDoubleSpinBox(this)),
      m_starMinFwhmSpin(new QDoubleSpinBox(this)),
      m_transformationModelCombo(new QComboBox(this)),
      m_starDetectionMethodCombo(new QComboBox(this)),
      m_starMaxStarsSpin(new QSpinBox(this)),
      m_starMaxRefinedSpin(new QSpinBox(this)),
      m_starMatchToleranceSpin(new QDoubleSpinBox(this)),
      m_starMaxEccentricitySpin(new QDoubleSpinBox(this)),
      // Alignment
      m_alignMethodCombo(new QComboBox(this)),
      m_alignRefModeCombo(new QComboBox(this)),
      m_drizzleScaleSpin(new QDoubleSpinBox(this)),
      m_drizzleDropSizeSpin(new QDoubleSpinBox(this)),
      m_cfaDrizzleChk(new QCheckBox("CFA Sparse Drizzle (Un-debayered OSC)", this)),
      m_alignMutuallyChk(new QCheckBox(this)),
      m_interpolationMethodCombo(new QComboBox(this)),
      // Background Extraction
      m_runBgeChk(new QCheckBox(this)),
      m_bgeMethodCombo(new QComboBox(this)),
      m_bgeOrderSlider(new QSlider(Qt::Horizontal, this)),
      m_bgeOrderSpin(new QSpinBox(this)),
      m_bgeRbfSmoothingSlider(new QSlider(Qt::Horizontal, this)),
      m_bgeRbfSmoothingSpin(new QDoubleSpinBox(this)),
      m_bgeGridColsSpin(new QSpinBox(this)),
      m_bgeGridRowsSpin(new QSpinBox(this)),
      m_bgeAutoExcludeChk(new QCheckBox("Enable Rejection", this)),
      m_bgeMaxDeviationSpin(new QDoubleSpinBox(this)),
      m_bgeMaxStructureSpin(new QDoubleSpinBox(this)),
      // Light Stacking
      m_lightStackMethodCombo(new QComboBox(this)),
      m_lightRejectionCombo(new QComboBox(this)),
      m_lightSigmaLowSpin(new QDoubleSpinBox(this)),
      m_lightSigmaHighSpin(new QDoubleSpinBox(this)),
      m_lightScaleAdditiveChk(new QCheckBox(this)),
      m_lightScaleMultiplicativeChk(new QCheckBox(this)),
      // Postprocessing
      m_autocropChk(new QCheckBox("Autocrop Stacks (Crop to common bounding rectangle)", this)),
      m_correctPedestalChk(new QCheckBox("Correct Pedestal (Remove Negative Values)", this)),
      m_clampMaxChk(new QCheckBox("Clamp Maximum Values to 1.0", this)),
      m_platesolveStacksChk(new QCheckBox("Platesolve Stacks", this)),
      m_platesolveSolverCombo(new QComboBox(this)),
      m_platesolveBlindChk(new QCheckBox("Blind Solve", this)),
      m_platesolveRaSpin(new QDoubleSpinBox(this)),
      m_platesolveDecSpin(new QDoubleSpinBox(this)),
      m_platesolveFocalLengthSpin(new QDoubleSpinBox(this)),
      m_platesolvePixelSizeSpin(new QDoubleSpinBox(this)),
      // Other
      m_previewTree(new QTreeWidget(this)),
      m_processTree(new QTreeWidget(this)),
      m_processFormulaText(new QTextEdit(this)),
      m_plotWidget(new StatsPlotWidget(this)),
      m_metricCombo(new QComboBox(this)),
      m_minSpin(new QDoubleSpinBox(this)),
      m_maxSpin(new QDoubleSpinBox(this)),
      m_selectionTable(new QTableWidget(this)),
      m_resumeBtn(new QPushButton("Execute Align && Stack", this)),
      m_filterSelectCombo(new QComboBox(this)),
      m_progressBar(new QProgressBar(this)),
      m_cancelBtn(new QPushButton("Cancel", this)),
      m_runBtn(new QPushButton("Execute Calibrate && Register", this)),
      m_alignStackBtn(new QPushButton("Execute Align && Stack", this)),
      m_stepsTable(new QTableWidget(this)) {

    setObjectName("PreprocessingWizardDialog");
    setWindowTitle("Preprocessing Wizard (PPW)");
    resize(850, 600);
    setStyleSheet(
        "QDialog#PreprocessingWizardDialog { background-color: #202020; color: #ffffff; font-family: 'Segoe UI', Arial, sans-serif; font-size: 11px; }"
        "QTabWidget::panel { border: 1px solid #3c3c3c; background-color: #202020; }"
        "QTabBar::tab { background-color: #2d2d2d; color: #aaaaaa; border: 1px solid #3c3c3c; border-bottom: none; padding: 6px 12px; border-top-left-radius: 4px; border-top-right-radius: 4px; }"
        "QTabBar::tab:selected { background-color: #202020; color: #ffffff; font-weight: bold; border-bottom: 1px solid #202020; }"
        "QTabBar::tab:hover:!selected { background-color: #353535; color: #ffffff; }"
        "QLabel { background-color: transparent; color: #aaaaaa; }"
        "QLabel:disabled { color: #555555; }"
        "QLineEdit { background-color: #2d2d2d; color: #ffffff; border: 1px solid #444444; padding: 4px 8px; border-radius: 4px; }"
        "QLineEdit:disabled { background-color: #1a1a1a; color: #555555; border-color: #2d2d2d; }"
        "QComboBox { background-color: #2d2d2d; color: #ffffff; border: 1px solid #444444; padding: 4px 8px; border-radius: 4px; }"
        "QComboBox:disabled { background-color: #1a1a1a; color: #555555; border-color: #2d2d2d; }"
        "QComboBox QAbstractItemView { background-color: #2a2a2a; color: #ffffff; selection-background-color: #007acc; }"
        "QDoubleSpinBox { background-color: #2d2d2d; color: #ffffff; border: 1px solid #444444; padding: 4px 8px; border-radius: 4px; }"
        "QDoubleSpinBox:disabled { background-color: #1a1a1a; color: #555555; border-color: #2d2d2d; }"
        "QSpinBox { background-color: #2d2d2d; color: #ffffff; border: 1px solid #444444; padding: 4px 8px; border-radius: 4px; }"
        "QSpinBox:disabled { background-color: #1a1a1a; color: #555555; border-color: #2d2d2d; }"
        "QCheckBox { background-color: transparent; color: #ffffff; }"
        "QCheckBox:disabled { color: #555555; }"
        "QGroupBox { font-weight: bold; border: 1px solid #444444; margin-top: 10px; padding: 8px; color: #ffffff; border-radius: 4px; }"
        "QGroupBox:disabled { color: #555555; border-color: #2d2d2d; }"
        "QTableWidget, QTreeWidget, QTextEdit { background-color: #1a1a1a; color: #eeeeee; gridline-color: #2d2d2d; border: 1px solid #3c3c3c; border-radius: 4px; }"
        "QHeaderView::section { background-color: #2d2d2d; color: #aaaaaa; padding: 4px; border: 1px solid #3c3c3c; font-weight: bold; }"
        "QTableWidget::item:selected, QTreeWidget::item:selected { background-color: #007acc; color: #ffffff; }"
        "QPushButton { background-color: #2d2d2d; color: #ffffff; border: 1px solid #444444; padding: 6px 12px; border-radius: 4px; font-weight: bold; }"
        "QPushButton:hover { background-color: #353535; }"
        "QPushButton:pressed { background-color: #007acc; }"
        "QPushButton:disabled { background-color: #1a1a1a; color: #555555; border-color: #2d2d2d; }");

    QVBoxLayout* mainLayout = new QVBoxLayout(this);
    mainLayout->setContentsMargins(12, 12, 12, 12);
    mainLayout->setSpacing(10);

    mainLayout->addWidget(m_tabs, 1);

    // 1. Files Tab
    QWidget* filesTab = new QWidget(this);
    QVBoxLayout* filesLayout = new QVBoxLayout(filesTab);
    filesLayout->setContentsMargins(10, 10, 10, 10);
    filesLayout->setSpacing(8);

    m_filesTable->setColumnCount(8);
    m_filesTable->setHorizontalHeaderLabels({"File Path", "Type", "Filter", "Exposure (s)", "Binning", "Width", "Height", "Gain"});
    m_filesTable->horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);
    m_filesTable->horizontalHeader()->setStretchLastSection(false);
    m_filesTable->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    m_filesTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_filesTable->setSortingEnabled(true);
    m_filesTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    filesLayout->addWidget(m_filesTable, 1);

    QHBoxLayout* fileBtns = new QHBoxLayout();
    fileBtns->addWidget(m_addFilesBtn);
    fileBtns->addWidget(m_addDirBtn);
    fileBtns->addWidget(m_removeBtn);
    fileBtns->addWidget(m_clearBtn);
    filesLayout->addLayout(fileBtns);
    m_tabs->addTab(filesTab, "Files");

    // 2. Control Tab — collapsible-section design inside a QScrollArea
    m_tabs->addTab(createControlTab(), "Control");



    // 3. Groups Tab
    QWidget* groupsTab = new QWidget(this);
    QVBoxLayout* groupsLayout = new QVBoxLayout(groupsTab);
    m_previewTree->setColumnCount(6);
    m_previewTree->setItemDelegateForColumn(0, new LeftElideDelegate(this));
    m_previewTree->setHeaderLabels({"Grouping Structure", "Count", "Filter", "Exposure", "Gain", "Binning"});
    m_previewTree->header()->setSectionResizeMode(QHeaderView::Interactive);
    m_previewTree->header()->setStretchLastSection(false);
    m_previewTree->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    m_previewTree->setSortingEnabled(true);
    groupsLayout->addWidget(m_previewTree);
    m_tabs->addTab(groupsTab, "Groups");

    // 3b. Process Tab
    QWidget* processTab = new QWidget(this);
    QVBoxLayout* processLayout = new QVBoxLayout(processTab);
    m_processTree->setColumnCount(6);
    m_processTree->setItemDelegateForColumn(0, new LeftElideDelegate(this));
    m_processTree->setHeaderLabels({"Process Flow", "Count", "Filter", "Exposure", "Gain", "Binning"});
    m_processTree->header()->setSectionResizeMode(QHeaderView::Interactive);
    m_processTree->header()->setStretchLastSection(false);
    m_processTree->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    m_processTree->setSortingEnabled(true);
    processLayout->addWidget(m_processTree, 1);

    m_processFormulaText->setReadOnly(true);
    m_processFormulaText->setFixedHeight(120);
    processLayout->addWidget(new QLabel("Staged Calibration Equations:", this));
    processLayout->addWidget(m_processFormulaText);
    m_tabs->addTab(processTab, "Process");

    // 4. Frame Selection Tab
    m_selectTab = new QWidget();
    QVBoxLayout* selectLayout = new QVBoxLayout(m_selectTab);
    selectLayout->setContentsMargins(10, 10, 10, 10);
    selectLayout->setSpacing(8);

    selectLayout->addWidget(m_plotWidget, 1);

    QHBoxLayout* selectCtrlLayout = new QHBoxLayout();
    selectCtrlLayout->addWidget(new QLabel("Light Group Filter:", this));
    selectCtrlLayout->addWidget(m_filterSelectCombo);

    m_metricCombo->addItem("Star Count", "starCount");
    m_metricCombo->addItem("FWHM", "fwhm");
    m_metricCombo->addItem("SNR", "snr");
    m_metricCombo->addItem("Sky Background", "skyBackground");
    selectCtrlLayout->addWidget(new QLabel("Plot Metric:", this));
    selectCtrlLayout->addWidget(m_metricCombo);

    m_minSpin->setRange(-1000.0, 10000.0);
    m_maxSpin->setRange(-1000.0, 10000.0);
    selectCtrlLayout->addWidget(new QLabel("Min:", this));
    selectCtrlLayout->addWidget(m_minSpin);
    selectCtrlLayout->addWidget(new QLabel("Max:", this));
    selectCtrlLayout->addWidget(m_maxSpin);
    selectLayout->addLayout(selectCtrlLayout);

    QLabel* reviewHintLabel = new QLabel(
        "Click column headers to sort. Double-click or press Enter to open viewer, Up/Down to blink, Space to toggle Keep/Reject. Amber flags are visual cues only.",
        this);
    reviewHintLabel->setStyleSheet("color: #9aa5b1; font-size: 11px;");
    reviewHintLabel->setWordWrap(true);
    selectLayout->addWidget(reviewHintLabel);

    m_selectionTable->setColumnCount(8);
    m_selectionTable->setHorizontalHeaderLabels({"Use", "Frame Name", "Date/Time", "Star Count", "FWHM", "SNR", "Sky Bg", "Flags"});
    m_selectionTable->horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);
    m_selectionTable->horizontalHeader()->setStretchLastSection(true);
    m_selectionTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_selectionTable->setSelectionMode(QAbstractItemView::SingleSelection);
    m_selectionTable->setSortingEnabled(true);
    m_selectionTable->installEventFilter(this);
    connect(m_selectionTable, &QTableWidget::cellDoubleClicked, this, &PreprocessingWizardDialog::onSelectionCellDoubleClicked);
    connect(m_selectionTable, &QTableWidget::itemChanged, this, &PreprocessingWizardDialog::onSelectionTableItemChanged);
    connect(m_selectionTable, &QTableWidget::currentCellChanged, this, &PreprocessingWizardDialog::onSelectionCurrentRowChanged);
    selectLayout->addWidget(m_selectionTable, 1);

    m_resumeBtn->setEnabled(false);
    selectLayout->addWidget(m_resumeBtn);

    // 6. Execute Tab
    QWidget* progressTab = new QWidget(this);
    QVBoxLayout* progressLayout = new QVBoxLayout(progressTab);

    m_stepsTable->setColumnCount(5);
    m_stepsTable->setHorizontalHeaderLabels({"Planned Step", "Stage", "Status", "Progress", "Elapsed"});
    m_stepsTable->horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);
    m_stepsTable->horizontalHeader()->setStretchLastSection(true);
    m_stepsTable->setSelectionMode(QAbstractItemView::NoSelection);
    m_stepsTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    progressLayout->addWidget(m_stepsTable, 1);

    progressLayout->addWidget(m_progressBar);

    QHBoxLayout* progressBtns = new QHBoxLayout();
    progressBtns->addWidget(m_runBtn);
    m_alignStackBtn->setEnabled(false);
    progressBtns->addWidget(m_alignStackBtn);
    m_cancelBtn->setEnabled(false);
    progressBtns->addWidget(m_cancelBtn);
    progressLayout->addLayout(progressBtns);
    m_tabs->addTab(progressTab, "Execute");

    // Connects
    connect(m_addFilesBtn, &QPushButton::clicked, this, &PreprocessingWizardDialog::onAddFiles);
    connect(m_addDirBtn, &QPushButton::clicked, this, &PreprocessingWizardDialog::onAddDirectories);
    connect(m_removeBtn, &QPushButton::clicked, this, &PreprocessingWizardDialog::onRemoveSelected);
    connect(m_clearBtn, &QPushButton::clicked, this, &PreprocessingWizardDialog::onClearAll);
    connect(m_runBtn, &QPushButton::clicked, this, &PreprocessingWizardDialog::onRunCalibrationRegister);
    connect(m_alignStackBtn, &QPushButton::clicked, this, &PreprocessingWizardDialog::onResumeStacking);
    connect(m_resumeBtn, &QPushButton::clicked, this, &PreprocessingWizardDialog::onResumeStacking);
    connect(m_cancelBtn, &QPushButton::clicked, this, &PreprocessingWizardDialog::onCancel);

    connect(m_metricCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, &PreprocessingWizardDialog::onMetricChanged);
    connect(m_minSpin, qOverload<double>(&QDoubleSpinBox::valueChanged), this, &PreprocessingWizardDialog::onSpinBoxChanged);
    connect(m_maxSpin, qOverload<double>(&QDoubleSpinBox::valueChanged), this, &PreprocessingWizardDialog::onSpinBoxChanged);
    connect(m_outPrefixEdit, &QLineEdit::textChanged, this, &PreprocessingWizardDialog::updatePreview);
    connect(m_strictDarkChk, &QCheckBox::checkStateChanged, this, &PreprocessingWizardDialog::updatePreview);
    connect(m_expToleranceSpin, qOverload<double>(&QDoubleSpinBox::valueChanged), this, &PreprocessingWizardDialog::updatePreview);
    connect(m_debayerChk, &QCheckBox::checkStateChanged, this, &PreprocessingWizardDialog::updatePreview);

    auto triggerPlanUpdate = [this]() {
        if (!m_activeWorker && !m_stage1Completed) {
            updateStepsPlan("calibrate_register");
        }
    };

    connect(m_tabs, &QTabWidget::currentChanged, this, [this, triggerPlanUpdate](int index) {
        if (m_tabs->tabText(index) == "Execute") {
            triggerPlanUpdate();
        }
    });

    connect(m_autocropChk, &QCheckBox::toggled, this, triggerPlanUpdate);
    connect(m_correctPedestalChk, &QCheckBox::toggled, this, triggerPlanUpdate);
    connect(m_clampMaxChk, &QCheckBox::toggled, this, triggerPlanUpdate);
    connect(m_platesolveStacksChk, &QCheckBox::toggled, this, triggerPlanUpdate);
    connect(m_runBgeChk, &QCheckBox::toggled, this, triggerPlanUpdate);
    connect(m_alignMutuallyChk, &QCheckBox::toggled, this, triggerPlanUpdate);
    connect(m_plotWidget, &StatsPlotWidget::rangeChanged, this, [this](double minVal, double maxVal) {
        m_minSpin->blockSignals(true);
        m_maxSpin->blockSignals(true);
        m_minSpin->setValue(minVal);
        m_maxSpin->setValue(maxVal);
        m_minSpin->blockSignals(false);
        m_maxSpin->blockSignals(false);
        onRangeChanged(minVal, maxVal);
    });
    connect(m_filterSelectCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, &PreprocessingWizardDialog::onFilterSelectionChanged);
    connect(m_previewTree, &QTreeWidget::itemExpanded, this, &PreprocessingWizardDialog::recomputeColumnWidths);
    connect(m_previewTree, &QTreeWidget::itemCollapsed, this, &PreprocessingWizardDialog::recomputeColumnWidths);
    connect(m_processTree, &QTreeWidget::itemExpanded, this, &PreprocessingWizardDialog::recomputeColumnWidths);
    connect(m_processTree, &QTreeWidget::itemCollapsed, this, &PreprocessingWizardDialog::recomputeColumnWidths);
    connect(m_filesTable, &QTableWidget::itemDoubleClicked, this, &PreprocessingWizardDialog::onFileDoubleClicked);
    connect(m_previewTree, &QTreeWidget::itemDoubleClicked, this, &PreprocessingWizardDialog::onTreeItemDoubleClicked);
    connect(m_processTree, &QTreeWidget::itemDoubleClicked, this, &PreprocessingWizardDialog::onTreeItemDoubleClicked);
    // (Process folder is derived from CWD + preferences, no default needed here)
}


void PreprocessingWizardDialog::resizeEvent(QResizeEvent* event) {
    QDialog::resizeEvent(event);
    recomputeColumnWidths();
}

void PreprocessingWizardDialog::logMessage(const QString& msg) {
    Logger::info("Preprocessing", msg);
}


QMdiArea* PreprocessingWizardDialog::findMdiArea() const {
    QWidget* p = parentWidget();
    while (p) {
        if (auto* mw = qobject_cast<QMainWindow*>(p)) {
            return mw->findChild<QMdiArea*>();
        }
        p = p->parentWidget();
    }
    return nullptr;
}


int PreprocessingWizardDialog::getTabIndex(const QString& label) const {
    for (int i = 0; i < m_tabs->count(); ++i) {
        if (m_tabs->tabText(i) == label) {
            return i;
        }
    }
    return -1;
}

bool PreprocessingWizardDialog::eventFilter(QObject* watched, QEvent* event) {
    if (watched == m_selectionTable && event->type() == QEvent::KeyPress) {
        auto* keyEv = static_cast<QKeyEvent*>(event);
        int row = m_selectionTable->currentRow();
        if (row >= 0) {
            if (keyEv->key() == Qt::Key_Space) {
                if (QTableWidgetItem* checkItem = m_selectionTable->item(row, 0)) {
                    if (checkItem->flags() & Qt::ItemIsUserCheckable) {
                        checkItem->setCheckState(checkItem->checkState() == Qt::Checked ? Qt::Unchecked : Qt::Checked);
                    }
                }
                return true;
            } else if (keyEv->key() == Qt::Key_Return || keyEv->key() == Qt::Key_Enter) {
                onSelectionCellDoubleClicked(row, 1);
                return true;
            }
        }
    }
    return QDialog::eventFilter(watched, event);
}


void PreprocessingWizardDialog::changeEvent(QEvent* event) {
    if (event->type() == QEvent::ActivationChange) {
        if (isActiveWindow()) {
            if (!m_registeredLightsName.empty() && m_workspace.contains(m_registeredLightsName)) {
                auto batch = std::get<ImageBatchPtr>(m_workspace.getElement(m_registeredLightsName));
                m_selectionTable->blockSignals(true);
                for (int row = 0; row < m_selectionTable->rowCount(); ++row) {
                    if (QTableWidgetItem* checkItem = m_selectionTable->item(row, 0)) {
                        int frameIdx = checkItem->data(Qt::UserRole).toInt();
                        if (frameIdx >= 0 && frameIdx < batch->count()) {
                            bool manual = batch->isFrameManuallySelected(frameIdx);
                            checkItem->setCheckState(manual ? Qt::Checked : Qt::Unchecked);
                        }
                    }
                }
                m_selectionTable->blockSignals(false);
                updateSelectionTableFilterFlags();
                onMetricChanged(m_metricCombo->currentIndex());
                m_plotWidget->update();
            }
        }
    }
    QDialog::changeEvent(event);
}


} // namespace blastro
