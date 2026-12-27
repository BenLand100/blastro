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

#include "PreferencesWindow.h"
#include "core/Preferences.h"
#include <QVBoxLayout>
#include <QMdiSubWindow>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QGroupBox>
#include <QLabel>
#include <QPushButton>
#include <QFileDialog>
#include <QMessageBox>
#include <QMainWindow>
#include <QStatusBar>
#include <QTabWidget>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QScrollArea>

namespace blastro {

PreferencesWindow::PreferencesWindow(QWidget* parent)
    : QWidget(parent) {
    
    setWindowTitle("BLastro Preferences");
    resize(520, 520);

    setStyleSheet(
        "QWidget { background-color: #202020; color: #ffffff; }"
        "QLabel { background-color: transparent; color: #aaaaaa; font-size: 11px; }"
        "QLineEdit { background-color: #3a3a3a; color: #ffffff; border: 1px solid #555555; padding: 3px 6px; border-radius: 3px; font-size: 11px; }"
        "QSpinBox { background-color: #3a3a3a; color: #ffffff; border: 1px solid #555555; padding: 3px 6px; border-radius: 3px; font-size: 11px; }"
        "QCheckBox { background-color: transparent; color: #ffffff; font-size: 11px; }"
        "QPushButton { background-color: #3a3a3a; color: #ffffff; border: 1px solid #555555; padding: 4px 10px; border-radius: 3px; font-size: 11px; font-weight: bold; }"
        "QPushButton:hover { background-color: #4a4a4a; }"
        "QPushButton:pressed { background-color: #007acc; }"
        "QPushButton#primaryButton { background-color: #007acc; border-color: #007acc; color: #ffffff; }"
        "QPushButton#primaryButton:hover { background-color: #008be5; }"
        "QPushButton#primaryButton:pressed { background-color: #0060a0; }"
        "QGroupBox { font-weight: bold; border: 1px solid #555555; margin-top: 10px; padding: 12px; color: #ffffff; }"
        "QGroupBox::title { subcontrol-origin: margin; left: 10px; }"
        "QTabWidget::pane { border: 1px solid #555555; background-color: #202020; top: -1px; }"
        "QTabBar::tab { background-color: #333333; color: #aaaaaa; padding: 6px 12px; border: 1px solid #555555; border-bottom: none; border-top-left-radius: 4px; border-top-right-radius: 4px; font-size: 11px; font-weight: bold; margin-right: 2px; }"
        "QTabBar::tab:selected { background-color: #202020; color: #ffffff; border-bottom: 1px solid #202020; }"
        "QTabBar::tab:hover { background-color: #444444; color: #ffffff; }"
    );

    QVBoxLayout* mainLayout = new QVBoxLayout(this);
    mainLayout->setContentsMargins(15, 15, 15, 15);
    mainLayout->setSpacing(15);

    QTabWidget* tabWidget = new QTabWidget(this);

    // Tab 1: General Settings
    QScrollArea* generalScroll = new QScrollArea(this);
    generalScroll->setWidgetResizable(true);
    generalScroll->setFrameShape(QFrame::NoFrame);
    QWidget* generalTab = new QWidget(this);
    QVBoxLayout* generalLayout = new QVBoxLayout(generalTab);
    generalLayout->setContentsMargins(10, 10, 10, 10);
    generalLayout->setSpacing(10);

    // Group 1: RC-Astro CLI Settings
    QGroupBox* rcAstroGroup = new QGroupBox("RC-Astro CLI Tools", this);
    QFormLayout* rcAstroForm = new QFormLayout(rcAstroGroup);
    rcAstroForm->setSpacing(8);

    m_rcAstroPathEdit = new QLineEdit(this);
    m_rcAstroPathEdit->setPlaceholderText("Auto-detect 'rc-astro' on PATH (leave blank for default)");
    m_rcAstroPathEdit->setToolTip("Path to the rc-astro CLI binary. Leave empty to automatically detect 'rc-astro' on your system PATH.");
    QPushButton* btnBrowseRcAstro = new QPushButton("Browse", this);
    connect(btnBrowseRcAstro, &QPushButton::clicked, this, &PreferencesWindow::onBrowseRcAstro);
    QHBoxLayout* layoutRcAstro = new QHBoxLayout();
    layoutRcAstro->addWidget(m_rcAstroPathEdit, 1);
    layoutRcAstro->addWidget(btnBrowseRcAstro);
    rcAstroForm->addRow("RC-Astro CLI Binary:", layoutRcAstro);

    m_rcAstroDeviceEdit = new QLineEdit(this);
    m_rcAstroDeviceEdit->setPlaceholderText("auto");
    m_rcAstroDeviceEdit->setToolTip("Default compute device designator for RC-Astro CLI runs: auto, gpu, gpu0, gpu1, ..., or cpu.");
    rcAstroForm->addRow("Default Compute Device:", m_rcAstroDeviceEdit);

    std::string detectedRc = Preferences::instance().resolveRcAstroBinaryPath();
    QLabel* rcStatusLabel = new QLabel(
        detectedRc.empty()
            ? "Status: rc-astro not found on PATH or configured path."
            : QString("Status: Detected at %1").arg(QString::fromStdString(detectedRc)),
        this);
    rcStatusLabel->setStyleSheet(detectedRc.empty() ? "color: #d4a056; font-size: 10px;" : "color: #7ec87e; font-size: 10px;");
    rcAstroForm->addRow("", rcStatusLabel);

    m_cliPluginFolderEdit = new QLineEdit(this);
    m_cliPluginFolderEdit->setToolTip("Directory auto-scanned for executable CLI plugins implementing the BLastro/RC-Astro JSON schema protocol.");
    QPushButton* btnBrowseCliFolder = new QPushButton("Browse", this);
    connect(btnBrowseCliFolder, &QPushButton::clicked, this, &PreferencesWindow::onBrowseCliPluginFolder);
    QHBoxLayout* layoutCliFolder = new QHBoxLayout();
    layoutCliFolder->addWidget(m_cliPluginFolderEdit, 1);
    layoutCliFolder->addWidget(btnBrowseCliFolder);
    rcAstroForm->addRow("CLI Plugins Folder:", layoutCliFolder);

    m_cliPluginBinsList = new QListWidget(this);
    m_cliPluginBinsList->setMaximumHeight(80);
    m_cliPluginBinsList->setToolTip("Additional schema-driven CLI plugin executables (in addition to rc-astro and the CLI Plugins Folder).");
    QPushButton* btnAddCliBin = new QPushButton("Add Binary...", this);
    QPushButton* btnRemoveCliBin = new QPushButton("Remove", this);
    connect(btnAddCliBin, &QPushButton::clicked, this, &PreferencesWindow::onAddCliPluginBinary);
    connect(btnRemoveCliBin, &QPushButton::clicked, this, &PreferencesWindow::onRemoveCliPluginBinary);
    QVBoxLayout* cliBinBtnCol = new QVBoxLayout();
    cliBinBtnCol->addWidget(btnAddCliBin);
    cliBinBtnCol->addWidget(btnRemoveCliBin);
    cliBinBtnCol->addStretch(1);
    QHBoxLayout* cliBinRow = new QHBoxLayout();
    cliBinRow->addWidget(m_cliPluginBinsList, 1);
    cliBinRow->addLayout(cliBinBtnCol);
    rcAstroForm->addRow("Extra CLI Plugins:", cliBinRow);

    // Optional external AI tools: StarNet & GraXpert
    m_starNetPathEdit = new QLineEdit(this);
    m_starNetPathEdit->setPlaceholderText("Auto-detect 'starnet2' / 'starnet++' on PATH (leave blank for default)");
    m_starNetPathEdit->setToolTip("Path to StarNet2 (starnet2) or legacy StarNet++ (starnet++) CLI binary.");
    QPushButton* btnBrowseStarNet = new QPushButton("Browse", this);
    connect(btnBrowseStarNet, &QPushButton::clicked, this, &PreferencesWindow::onBrowseStarNet);
    QHBoxLayout* layoutStarNet = new QHBoxLayout();
    layoutStarNet->addWidget(m_starNetPathEdit, 1);
    layoutStarNet->addWidget(btnBrowseStarNet);
    rcAstroForm->addRow("StarNet CLI Binary:", layoutStarNet);

    std::string detectedStarNet = Preferences::instance().resolveStarNetBinaryPath();
    QLabel* starNetStatusLabel = new QLabel(
        detectedStarNet.empty()
            ? "Status: StarNet not found on PATH or configured path."
            : QString("Status: Detected at %1").arg(QString::fromStdString(detectedStarNet)),
        this);
    starNetStatusLabel->setStyleSheet(detectedStarNet.empty() ? "color: #d4a056; font-size: 10px;" : "color: #7ec87e; font-size: 10px;");
    rcAstroForm->addRow("", starNetStatusLabel);

    m_graXpertPathEdit = new QLineEdit(this);
    m_graXpertPathEdit->setPlaceholderText("Auto-detect GraXpert on PATH or standard install folder");
    m_graXpertPathEdit->setToolTip("Path to GraXpert executable (or GraXpert.app on macOS).");
    QPushButton* btnBrowseGraXpert = new QPushButton("Browse", this);
    connect(btnBrowseGraXpert, &QPushButton::clicked, this, &PreferencesWindow::onBrowseGraXpert);
    QHBoxLayout* layoutGraXpert = new QHBoxLayout();
    layoutGraXpert->addWidget(m_graXpertPathEdit, 1);
    layoutGraXpert->addWidget(btnBrowseGraXpert);
    rcAstroForm->addRow("GraXpert Binary:", layoutGraXpert);

    m_graXpertGpuChk = new QCheckBox("Enable GPU acceleration by default for GraXpert", this);
    rcAstroForm->addRow("", m_graXpertGpuChk);

    std::string detectedGx = Preferences::instance().resolveGraXpertBinaryPath();
    QLabel* gxStatusLabel = new QLabel(
        detectedGx.empty()
            ? "Status: GraXpert not found on PATH or standard install folders."
            : QString("Status: Detected at %1").arg(QString::fromStdString(detectedGx)),
        this);
    gxStatusLabel->setStyleSheet(detectedGx.empty() ? "color: #d4a056; font-size: 10px;" : "color: #7ec87e; font-size: 10px;");
    rcAstroForm->addRow("", gxStatusLabel);

    generalLayout->addWidget(rcAstroGroup);

    // Group 2: Path Configurations
    QGroupBox* pathsGroup = new QGroupBox("Path Configurations", this);
    QFormLayout* pathsForm = new QFormLayout(pathsGroup);
    pathsForm->setSpacing(8);

    m_tempEdit = new QLineEdit(this);
    QPushButton* btnBrowseTemp = new QPushButton("Browse", this);
    connect(btnBrowseTemp, &QPushButton::clicked, this, &PreferencesWindow::onBrowseTemp);
    QHBoxLayout* layoutTemp = new QHBoxLayout();
    layoutTemp->addWidget(m_tempEdit, 1);
    layoutTemp->addWidget(btnBrowseTemp);
    pathsForm->addRow("Temporary Folder:", layoutTemp);

    m_processFolderEdit = new QLineEdit(this);
    m_processFolderEdit->setPlaceholderText("{workdir}/process");
    m_processFolderEdit->setToolTip("Path where intermediates and stage caches are stored.\n"
                                    "{workdir} expands to the current working directory (where outputs go).\n"
                                    "Omit {workdir} to use a relative subfolder or an absolute directory (e.g. /mnt/fast_ssd/blastro_cache).");
    pathsForm->addRow("Process / Cache Directory:", m_processFolderEdit);

    m_astapPathEdit = new QLineEdit(this);
    QPushButton* btnBrowseAstap = new QPushButton("Browse", this);
    connect(btnBrowseAstap, &QPushButton::clicked, this, &PreferencesWindow::onBrowseAstap);
    QHBoxLayout* layoutAstap = new QHBoxLayout();
    layoutAstap->addWidget(m_astapPathEdit, 1);
    layoutAstap->addWidget(btnBrowseAstap);
    pathsForm->addRow("ASTAP Binary Path:", layoutAstap);

    m_solveFieldPathEdit = new QLineEdit(this);
    QPushButton* btnBrowseSolveField = new QPushButton("Browse", this);
    connect(btnBrowseSolveField, &QPushButton::clicked, this, &PreferencesWindow::onBrowseSolveField);
    QHBoxLayout* layoutSolveField = new QHBoxLayout();
    layoutSolveField->addWidget(m_solveFieldPathEdit, 1);
    layoutSolveField->addWidget(btnBrowseSolveField);
    pathsForm->addRow("solve-field Binary Path:", layoutSolveField);

    generalLayout->addWidget(pathsGroup);

    // Group 3: System Resource Settings
    QGroupBox* sysGroup = new QGroupBox("System Resource Settings", this);
    QFormLayout* sysForm = new QFormLayout(sysGroup);
    sysForm->setSpacing(8);

    m_threadSpin = new QSpinBox(this);
    m_threadSpin->setRange(1, 64);
    sysForm->addRow("Maximum CPU Cores / Threads:", m_threadSpin);

    m_ramSpin = new QSpinBox(this);
    m_ramSpin->setRange(1, 512);
    m_ramSpin->setSuffix(" GB");
    sysForm->addRow("Maximum RAM Limit:", m_ramSpin);
    
    m_histLineWidthSpin = new QDoubleSpinBox(this);
    m_histLineWidthSpin->setRange(0.1, 5.0);
    m_histLineWidthSpin->setSingleStep(0.1);
    m_histLineWidthSpin->setDecimals(1);
    sysForm->addRow("Histogram Trace Thickness:", m_histLineWidthSpin);

    m_interpolateZoomChk = new QCheckBox("Bilinear interpolation when zoomed past 1:1", this);
    m_interpolateZoomChk->setToolTip(
        "When unchecked (default), zooming past 1:1 displays crisp nearest-neighbor pixels.");
    sysForm->addRow("Zoom Interpolation:", m_interpolateZoomChk);

    m_defaultCfaPreviewCombo = new QComboBox(this);
    m_defaultCfaPreviewCombo->addItem("Off (Grayscale)", "off");
    m_defaultCfaPreviewCombo->addItem("RGB per Pixel (CFA Mosaic)", "mosaic");
    m_defaultCfaPreviewCombo->addItem("On-the-Fly Debayer (Bilinear)", "debayer");
    m_defaultCfaPreviewCombo->setToolTip(
        "Default viewport preview mode when opening raw grayscale OSC images or batches with a BAYERPAT FITS keyword.");
    sysForm->addRow("Default Raw OSC Preview:", m_defaultCfaPreviewCombo);
    
    generalLayout->addWidget(sysGroup);
    generalLayout->addStretch(1);
    generalScroll->setWidget(generalTab);

    tabWidget->addTab(generalScroll, "General Settings");

    // Tab 2: PCL
    QWidget* pclTab = new QWidget(this);
    QVBoxLayout* pclTabLayout = new QVBoxLayout(pclTab);
    pclTabLayout->setContentsMargins(10, 10, 10, 10);
    pclTabLayout->setSpacing(10);

    QGroupBox* pclGroup = new QGroupBox("PCL Settings", this);
    QFormLayout* pclForm = new QFormLayout(pclGroup);
    pclForm->setSpacing(8);

    m_moduleEdit = new QLineEdit(this);
    QPushButton* btnBrowseModule = new QPushButton("Browse", this);
    connect(btnBrowseModule, &QPushButton::clicked, this, &PreferencesWindow::onBrowseModule);
    QHBoxLayout* layoutModule = new QHBoxLayout();
    layoutModule->addWidget(m_moduleEdit, 1);
    layoutModule->addWidget(btnBrowseModule);
    pclForm->addRow("PCL Module Folder (bin):", layoutModule);

    m_libEdit = new QLineEdit(this);
    QPushButton* btnBrowseLib = new QPushButton("Browse", this);
    connect(btnBrowseLib, &QPushButton::clicked, this, &PreferencesWindow::onBrowseLib);
    QHBoxLayout* layoutLib = new QHBoxLayout();
    layoutLib->addWidget(m_libEdit, 1);
    layoutLib->addWidget(btnBrowseLib);
    pclForm->addRow("PCL Lib Folder (shared libs):", layoutLib);

    m_libraryEdit = new QLineEdit(this);
    QPushButton* btnBrowseLibrary = new QPushButton("Browse", this);
    connect(btnBrowseLibrary, &QPushButton::clicked, this, &PreferencesWindow::onBrowseLibrary);
    QHBoxLayout* layoutLibrary = new QHBoxLayout();
    layoutLibrary->addWidget(m_libraryEdit, 1);
    layoutLibrary->addWidget(btnBrowseLibrary);
    pclForm->addRow("PCL Library Folder (AI models):", layoutLibrary);

    m_preloadChk = new QCheckBox("Preload all libraries in PCL lib folder on startup", this);
    pclForm->addRow("", m_preloadChk);

    m_tensorflowUrlEdit = new QLineEdit(this);
    pclForm->addRow("TensorFlow Download URL:", m_tensorflowUrlEdit);

    QPushButton* btnClearPcl = new QPushButton("Clear Installed PCL Plugins...", this);
    btnClearPcl->setToolTip("Remove all installed files from the configured PCL bin, lib, and library folders and clear PCL menu entries.");
    connect(btnClearPcl, &QPushButton::clicked, this, &PreferencesWindow::onClearPclPlugins);
    pclForm->addRow("", btnClearPcl);

    pclTabLayout->addWidget(pclGroup);

    QGroupBox* reposGroup = new QGroupBox("PCL Repositories List", this);
    QVBoxLayout* reposGroupLayout = new QVBoxLayout(reposGroup);
    reposGroupLayout->setSpacing(8);

    m_reposListWidget = new QListWidget(this);
    m_reposListWidget->setStyleSheet("background-color: #3a3a3a; color: #ffffff; border: 1px solid #555555; border-radius: 3px; font-size: 11px;");
    reposGroupLayout->addWidget(m_reposListWidget, 1);

    QHBoxLayout* addLayout = new QHBoxLayout();
    m_newRepoEdit = new QLineEdit(this);
    m_newRepoEdit->setPlaceholderText("Enter repository URL (e.g., https://example.com/)...");
    QPushButton* btnAddRepo = new QPushButton("Add", this);
    connect(btnAddRepo, &QPushButton::clicked, this, &PreferencesWindow::onAddRepo);
    QPushButton* btnRemoveRepo = new QPushButton("Remove", this);
    connect(btnRemoveRepo, &QPushButton::clicked, this, &PreferencesWindow::onRemoveRepo);

    addLayout->addWidget(m_newRepoEdit, 1);
    addLayout->addWidget(btnAddRepo);
    addLayout->addWidget(btnRemoveRepo);
    reposGroupLayout->addLayout(addLayout);

    pclTabLayout->addWidget(reposGroup, 1);
    tabWidget->addTab(pclTab, "PCL");

    // Tab 3: Catalogs
    QWidget* catalogsTab = new QWidget(this);
    QVBoxLayout* catalogsLayout = new QVBoxLayout(catalogsTab);
    catalogsLayout->setContentsMargins(10, 10, 10, 10);
    catalogsLayout->setSpacing(10);

    QGroupBox* apassGroup = new QGroupBox("APASS Catalog Mirror Settings", this);
    QFormLayout* apassForm = new QFormLayout(apassGroup);
    apassForm->setSpacing(8);

    m_apassPrimaryEdit = new QLineEdit(this);
    m_apassPrimaryEdit->setPlaceholderText("https://tapvizier.cds.unistra.fr/TAPVizieR/tap/sync");
    apassForm->addRow("Primary Mirror TAP URL:", m_apassPrimaryEdit);

    m_apassBackupEdit = new QLineEdit(this);
    m_apassBackupEdit->setPlaceholderText("https://vizier.cfa.harvard.edu/TAPVizieR/tap/sync");
    apassForm->addRow("Backup Mirror TAP URL:", m_apassBackupEdit);

    catalogsLayout->addWidget(apassGroup);

    QGroupBox* gaiaGroup = new QGroupBox("Gaia DR3 Catalog Mirror Settings", this);
    QFormLayout* gaiaForm = new QFormLayout(gaiaGroup);
    gaiaForm->setSpacing(8);

    m_gaiaPrimaryEdit = new QLineEdit(this);
    m_gaiaPrimaryEdit->setPlaceholderText("https://tapvizier.cds.unistra.fr/TAPVizieR/tap/sync");
    gaiaForm->addRow("Primary Mirror TAP URL:", m_gaiaPrimaryEdit);

    m_gaiaBackupEdit = new QLineEdit(this);
    m_gaiaBackupEdit->setPlaceholderText("https://vizier.cfa.harvard.edu/TAPVizieR/tap/sync");
    gaiaForm->addRow("Backup Mirror TAP URL:", m_gaiaBackupEdit);

    catalogsLayout->addWidget(gaiaGroup);

    QPushButton* resetMirrorsBtn = new QPushButton("Reset Catalog Mirrors to Default", this);
    connect(resetMirrorsBtn, &QPushButton::clicked, this, &PreferencesWindow::onResetCatalogMirrors);
    catalogsLayout->addWidget(resetMirrorsBtn);

    QGroupBox* sirilGroup = new QGroupBox("Siril Gaia DR3 & SPCC Data (Local + Remote HTTP Range)", this);
    QFormLayout* sirilForm = new QFormLayout(sirilGroup);
    sirilForm->setSpacing(8);

    m_sirilAstrometryEdit = new QLineEdit(this);
    m_sirilAstrometryEdit->setPlaceholderText("/path/to/SirilData/astrometry");
    QPushButton* btnBrowseSirilAstro = new QPushButton("Browse", this);
    connect(btnBrowseSirilAstro, &QPushButton::clicked, this, &PreferencesWindow::onBrowseSirilAstrometry);
    QHBoxLayout* layoutSirilAstro = new QHBoxLayout();
    layoutSirilAstro->addWidget(m_sirilAstrometryEdit, 1);
    layoutSirilAstro->addWidget(btnBrowseSirilAstro);
    sirilForm->addRow("Astrometry Catalog Folder:", layoutSirilAstro);

    m_sirilSpccCatalogEdit = new QLineEdit(this);
    m_sirilSpccCatalogEdit->setPlaceholderText("/path/to/SirilData/spcc_catalog");
    QPushButton* btnBrowseSirilSpccCat = new QPushButton("Browse", this);
    connect(btnBrowseSirilSpccCat, &QPushButton::clicked, this, &PreferencesWindow::onBrowseSirilSpccCatalog);
    QHBoxLayout* layoutSirilSpccCat = new QHBoxLayout();
    layoutSirilSpccCat->addWidget(m_sirilSpccCatalogEdit, 1);
    layoutSirilSpccCat->addWidget(btnBrowseSirilSpccCat);
    sirilForm->addRow("SPCC XP Catalog Folder:", layoutSirilSpccCat);

    m_sirilSpccDatabaseEdit = new QLineEdit(this);
    m_sirilSpccDatabaseEdit->setPlaceholderText("/path/to/SirilData/spcc_database");
    QPushButton* btnBrowseSirilSpccDb = new QPushButton("Browse", this);
    connect(btnBrowseSirilSpccDb, &QPushButton::clicked, this, &PreferencesWindow::onBrowseSirilSpccDatabase);
    QHBoxLayout* layoutSirilSpccDb = new QHBoxLayout();
    layoutSirilSpccDb->addWidget(m_sirilSpccDatabaseEdit, 1);
    layoutSirilSpccDb->addWidget(btnBrowseSirilSpccDb);
    sirilForm->addRow("SPCC Sensor/Filter DB Folder:", layoutSirilSpccDb);

    m_sirilRemotePrimaryEdit = new QLineEdit(this);
    m_sirilRemotePrimaryEdit->setPlaceholderText("https://zenodo.org/api/records/17988559/files/siril_cat1_healpix8_xpsamp_{chunk}.dat/content");
    sirilForm->addRow("Remote Range Primary URL:", m_sirilRemotePrimaryEdit);

    m_sirilRemoteBackupEdit = new QLineEdit(this);
    m_sirilRemoteBackupEdit->setPlaceholderText("https://huggingface.co/datasets/siril-spcc/gaia/resolve/main/siril_cat1_healpix8_xpsamp_{chunk}.dat");
    sirilForm->addRow("Remote Range Backup URL:", m_sirilRemoteBackupEdit);

    QLabel* sirilCredit = new QLabel(
        "Acknowledgments: These open-source Gaia DR3 HEALPix catalogs and SPCC sensor/filter/white-reference "
        "curves (GPLv3) are produced and maintained by the Siril team (https://siril.org, "
        "gitlab.com/free-astro/siril-spcc-database), built on ESA Gaia DR3 open data.", this);
    sirilCredit->setWordWrap(true);
    sirilCredit->setStyleSheet("color: #88a0b8; font-size: 8.5pt;");
    sirilForm->addRow(sirilCredit);

    catalogsLayout->addWidget(sirilGroup);
    catalogsLayout->addStretch(1);

    tabWidget->addTab(catalogsTab, "Catalogs");

    mainLayout->addWidget(tabWidget, 1);

    // Bottom buttons
    QHBoxLayout* btnLayout = new QHBoxLayout();
    btnLayout->addStretch(1);

    QPushButton* closeBtn = new QPushButton("Close", this);
    connect(closeBtn, &QPushButton::clicked, this, [this]() {
        QObject* current = this;
        while (current) {
            if (auto sub = qobject_cast<QMdiSubWindow*>(current)) {
                sub->close();
                return;
            }
            current = current->parent();
        }
        close();
    });
    btnLayout->addWidget(closeBtn);

    QPushButton* saveBtn = new QPushButton("Save", this);
    saveBtn->setObjectName("primaryButton");
    connect(saveBtn, &QPushButton::clicked, this, &PreferencesWindow::onSaveClicked);
    btnLayout->addWidget(saveBtn);

    mainLayout->addLayout(btnLayout);

    // Load current settings into fields
    Preferences& prefs = Preferences::instance();
    m_moduleEdit->setText(QString::fromStdString(prefs.getPclModuleFolder()));
    m_libEdit->setText(QString::fromStdString(prefs.getPclLibFolder()));
    m_libraryEdit->setText(QString::fromStdString(prefs.getPclLibraryFolder()));
    m_preloadChk->setChecked(prefs.getPclPreloadLibDir());
    m_tensorflowUrlEdit->setText(QString::fromStdString(prefs.getPclTensorflowDownloadUrl()));
    m_tempEdit->setText(QString::fromStdString(prefs.getTemporaryFolder()));
    m_processFolderEdit->setText(QString::fromStdString(prefs.getProcessFolderName()));
    m_astapPathEdit->setText(QString::fromStdString(prefs.getAstapBinaryPath()));
    m_solveFieldPathEdit->setText(QString::fromStdString(prefs.getSolveFieldBinaryPath()));
    m_rcAstroPathEdit->setText(QString::fromStdString(prefs.getRcAstroBinaryPath()));
    m_rcAstroDeviceEdit->setText(QString::fromStdString(prefs.getRcAstroDevice()));
    m_cliPluginFolderEdit->setText(QString::fromStdString(prefs.getCliPluginFolder()));
    m_cliPluginBinsList->clear();
    for (const auto& bin : prefs.getCliPluginBinaries()) {
        m_cliPluginBinsList->addItem(QString::fromStdString(bin));
    }
    m_starNetPathEdit->setText(QString::fromStdString(prefs.getStarNetBinaryPath()));
    m_graXpertPathEdit->setText(QString::fromStdString(prefs.getGraXpertBinaryPath()));
    m_graXpertGpuChk->setChecked(prefs.getGraXpertUseGpu());
    m_threadSpin->setValue(prefs.getThreadCount());
    m_ramSpin->setValue(prefs.getMaxRamUsage());
    m_histLineWidthSpin->setValue(prefs.getHistogramLineWidth());
    m_interpolateZoomChk->setChecked(prefs.getInterpolateZoomedPixels());
    int cfaIdx = m_defaultCfaPreviewCombo->findData(QString::fromStdString(prefs.getDefaultCfaPreviewMode()));
    m_defaultCfaPreviewCombo->setCurrentIndex(cfaIdx >= 0 ? cfaIdx : 0);

    m_apassPrimaryEdit->setText(QString::fromStdString(prefs.getApassPrimaryUrl()));
    m_apassBackupEdit->setText(QString::fromStdString(prefs.getApassBackupUrl()));
    m_gaiaPrimaryEdit->setText(QString::fromStdString(prefs.getGaiaPrimaryUrl()));
    m_gaiaBackupEdit->setText(QString::fromStdString(prefs.getGaiaBackupUrl()));
    m_sirilAstrometryEdit->setText(QString::fromStdString(prefs.getSirilAstrometryCatalogFolder()));
    m_sirilSpccCatalogEdit->setText(QString::fromStdString(prefs.getSirilSpccCatalogFolder()));
    m_sirilSpccDatabaseEdit->setText(QString::fromStdString(prefs.getSirilSpccDatabaseFolder()));
    m_sirilRemotePrimaryEdit->setText(QString::fromStdString(prefs.getSirilRemotePrimaryUrl()));
    m_sirilRemoteBackupEdit->setText(QString::fromStdString(prefs.getSirilRemoteBackupUrl()));

    m_reposListWidget->clear();
    for (const auto& repo : prefs.getUpdateRepositories()) {
        m_reposListWidget->addItem(QString::fromStdString(repo));
    }
}

void PreferencesWindow::onBrowseModule() {
    QString dir = QFileDialog::getExistingDirectory(this, "Select PCL Module Folder (bin)", m_moduleEdit->text());
    if (!dir.isEmpty()) {
        m_moduleEdit->setText(dir);
    }
}

void PreferencesWindow::onBrowseLib() {
    QString dir = QFileDialog::getExistingDirectory(this, "Select PCL Lib Folder (lib)", m_libEdit->text());
    if (!dir.isEmpty()) {
        m_libEdit->setText(dir);
    }
}

void PreferencesWindow::onBrowseLibrary() {
    QString dir = QFileDialog::getExistingDirectory(this, "Select PCL Library Folder (library)", m_libraryEdit->text());
    if (!dir.isEmpty()) {
        m_libraryEdit->setText(dir);
    }
}

void PreferencesWindow::onBrowseTemp() {
    QString dir = QFileDialog::getExistingDirectory(this, "Select Temporary Folder", m_tempEdit->text());
    if (!dir.isEmpty()) {
        m_tempEdit->setText(dir);
    }
}

void PreferencesWindow::onBrowseAstap() {
    QString path = QFileDialog::getOpenFileName(this, "Select ASTAP Binary", m_astapPathEdit->text());
    if (!path.isEmpty()) {
        m_astapPathEdit->setText(path);
    }
}

void PreferencesWindow::onBrowseSolveField() {
    QString path = QFileDialog::getOpenFileName(this, "Select solve-field Binary", m_solveFieldPathEdit->text());
    if (!path.isEmpty()) {
        m_solveFieldPathEdit->setText(path);
    }
}

void PreferencesWindow::onBrowseRcAstro() {
    QString startDir = m_rcAstroPathEdit->text().trimmed();
    if (startDir.isEmpty()) {
        startDir = "/opt/rc-astro";
    }
    QString path = QFileDialog::getOpenFileName(this, "Select rc-astro CLI Binary", startDir);
    if (!path.isEmpty()) {
        m_rcAstroPathEdit->setText(path);
    }
}

void PreferencesWindow::onBrowseCliPluginFolder() {
    QString dir = QFileDialog::getExistingDirectory(this, "Select CLI Plugins Folder", m_cliPluginFolderEdit->text());
    if (!dir.isEmpty()) {
        m_cliPluginFolderEdit->setText(dir);
    }
}

void PreferencesWindow::onAddCliPluginBinary() {
    QString path = QFileDialog::getOpenFileName(this, "Select CLI Plugin Executable", m_cliPluginFolderEdit->text());
    if (path.isEmpty()) return;
    for (int i = 0; i < m_cliPluginBinsList->count(); ++i) {
        if (m_cliPluginBinsList->item(i)->text() == path) return;
    }
    m_cliPluginBinsList->addItem(path);
}

void PreferencesWindow::onRemoveCliPluginBinary() {
    QListWidgetItem* item = m_cliPluginBinsList->currentItem();
    if (item) {
        delete m_cliPluginBinsList->takeItem(m_cliPluginBinsList->row(item));
    }
}

void PreferencesWindow::onBrowseStarNet() {
    QString path = QFileDialog::getOpenFileName(this, "Select StarNet CLI Binary (starnet2 / starnet++)", m_starNetPathEdit->text());
    if (!path.isEmpty()) {
        m_starNetPathEdit->setText(path);
    }
}

void PreferencesWindow::onBrowseGraXpert() {
    QString path = QFileDialog::getOpenFileName(this, "Select GraXpert Executable", m_graXpertPathEdit->text());
    if (!path.isEmpty()) {
        m_graXpertPathEdit->setText(path);
    }
}

void PreferencesWindow::onClearPclPlugins() {
    QStringList dirs = {
        m_moduleEdit->text().trimmed(),
        m_libEdit->text().trimmed(),
        m_libraryEdit->text().trimmed()
    };

    QString summary;
    for (const QString& d : dirs) {
        if (!d.isEmpty()) {
            summary += "  • " + d + "\n";
        }
    }

    auto reply = QMessageBox::question(
        this,
        "Clear Installed PCL Plugins",
        "This will permanently delete all installed PCL plugin files inside:\n\n" +
            summary +
            "\nPCL support will remain available if you install plugins again later.\n\nProceed?",
        QMessageBox::Yes | QMessageBox::No,
        QMessageBox::No);

    if (reply != QMessageBox::Yes) {
        return;
    }

    int removedCount = 0;
    QStringList failedPaths;
    for (const QString& dirPath : dirs) {
        if (dirPath.isEmpty()) continue;
        QDir dir(dirPath);
        if (!dir.exists()) continue;

        QFileInfoList entries = dir.entryInfoList(QDir::NoDotAndDotDot | QDir::AllEntries | QDir::Hidden);
        for (const QFileInfo& info : entries) {
            bool ok = false;
            if (info.isDir() && !info.isSymLink()) {
                QDir sub(info.absoluteFilePath());
                ok = sub.removeRecursively();
            } else {
                ok = QFile::remove(info.absoluteFilePath());
            }
            if (ok) {
                ++removedCount;
            } else {
                failedPaths.append(info.absoluteFilePath());
            }
        }
    }

    emit pclPluginsCleared();

    if (failedPaths.isEmpty()) {
        QMessageBox::information(
            this,
            "PCL Plugins Cleared",
            QString("Removed %1 installed PCL plugin item(s).").arg(removedCount));
    } else {
        QMessageBox::warning(
            this,
            "PCL Plugins Partially Cleared",
            QString("Removed %1 item(s), but failed to remove:\n%2")
                .arg(removedCount)
                .arg(failedPaths.join("\n")));
    }
}

void PreferencesWindow::onSaveClicked() {
    Preferences& prefs = Preferences::instance();
    prefs.setPclModuleFolder(m_moduleEdit->text().trimmed().toStdString());
    prefs.setPclLibFolder(m_libEdit->text().trimmed().toStdString());
    prefs.setPclLibraryFolder(m_libraryEdit->text().trimmed().toStdString());
    prefs.setPclPreloadLibDir(m_preloadChk->isChecked());
    prefs.setPclTensorflowDownloadUrl(m_tensorflowUrlEdit->text().trimmed().toStdString());
    prefs.setTemporaryFolder(m_tempEdit->text().trimmed().toStdString());
    QString folderName = m_processFolderEdit->text().trimmed();
    if (folderName.isEmpty()) folderName = "{workdir}/process";
    prefs.setProcessFolderName(folderName.toStdString());
    prefs.setAstapBinaryPath(m_astapPathEdit->text().trimmed().toStdString());
    prefs.setSolveFieldBinaryPath(m_solveFieldPathEdit->text().trimmed().toStdString());
    prefs.setRcAstroBinaryPath(m_rcAstroPathEdit->text().trimmed().toStdString());
    QString rcDev = m_rcAstroDeviceEdit->text().trimmed();
    prefs.setRcAstroDevice(rcDev.isEmpty() ? "auto" : rcDev.toStdString());
    prefs.setCliPluginFolder(m_cliPluginFolderEdit->text().trimmed().toStdString());
    std::vector<std::string> cliBins;
    for (int i = 0; i < m_cliPluginBinsList->count(); ++i) {
        std::string b = m_cliPluginBinsList->item(i)->text().trimmed().toStdString();
        if (!b.empty()) cliBins.push_back(b);
    }
    prefs.setCliPluginBinaries(cliBins);
    prefs.setStarNetBinaryPath(m_starNetPathEdit->text().trimmed().toStdString());
    prefs.setGraXpertBinaryPath(m_graXpertPathEdit->text().trimmed().toStdString());
    prefs.setGraXpertUseGpu(m_graXpertGpuChk->isChecked());
    prefs.setThreadCount(m_threadSpin->value());
    prefs.setMaxRamUsage(m_ramSpin->value());
    prefs.setHistogramLineWidth(m_histLineWidthSpin->value());
    prefs.setInterpolateZoomedPixels(m_interpolateZoomChk->isChecked());
    prefs.setDefaultCfaPreviewMode(m_defaultCfaPreviewCombo->currentData().toString().toStdString());

    prefs.setApassPrimaryUrl(m_apassPrimaryEdit->text().trimmed().toStdString());
    prefs.setApassBackupUrl(m_apassBackupEdit->text().trimmed().toStdString());
    prefs.setGaiaPrimaryUrl(m_gaiaPrimaryEdit->text().trimmed().toStdString());
    prefs.setGaiaBackupUrl(m_gaiaBackupEdit->text().trimmed().toStdString());
    prefs.setSirilAstrometryCatalogFolder(m_sirilAstrometryEdit->text().trimmed().toStdString());
    prefs.setSirilSpccCatalogFolder(m_sirilSpccCatalogEdit->text().trimmed().toStdString());
    prefs.setSirilSpccDatabaseFolder(m_sirilSpccDatabaseEdit->text().trimmed().toStdString());
    prefs.setSirilRemotePrimaryUrl(m_sirilRemotePrimaryEdit->text().trimmed().toStdString());
    prefs.setSirilRemoteBackupUrl(m_sirilRemoteBackupEdit->text().trimmed().toStdString());

    std::vector<std::string> repos;
    for (int i = 0; i < m_reposListWidget->count(); ++i) {
        repos.push_back(m_reposListWidget->item(i)->text().trimmed().toStdString());
    }
    prefs.setUpdateRepositories(repos);

    prefs.save();
    emit preferencesSaved();

    // Find main window status bar to show a message
    QWidget* p = parentWidget();
    while (p) {
        if (auto mw = qobject_cast<QMainWindow*>(p)) {
            if (auto sb = mw->statusBar()) {
                sb->showMessage("Preferences saved successfully", 3000);
            }
            break;
        }
        p = p->parentWidget();
    }

    QMessageBox::information(this, "Preferences Saved", "BLastro preferences have been saved successfully.");
    
    QObject* current = this;
    while (current) {
        if (auto sub = qobject_cast<QMdiSubWindow*>(current)) {
            sub->close();
            return;
        }
        current = current->parent();
    }
    close();
}

void PreferencesWindow::onAddRepo() {
    QString url = m_newRepoEdit->text().trimmed();
    if (!url.isEmpty()) {
        if (!url.endsWith('/')) {
            url.append('/');
        }
        m_reposListWidget->addItem(url);
        m_newRepoEdit->clear();
    }
}

void PreferencesWindow::onRemoveRepo() {
    QListWidgetItem* item = m_reposListWidget->currentItem();
    if (item) {
        delete m_reposListWidget->takeItem(m_reposListWidget->row(item));
    }
}

void PreferencesWindow::onResetCatalogMirrors() {
    m_apassPrimaryEdit->setText("https://tapvizier.cds.unistra.fr/TAPVizieR/tap/sync");
    m_apassBackupEdit->setText("https://vizier.cfa.harvard.edu/TAPVizieR/tap/sync");
    m_gaiaPrimaryEdit->setText("https://tapvizier.cds.unistra.fr/TAPVizieR/tap/sync");
    m_gaiaBackupEdit->setText("https://vizier.cfa.harvard.edu/TAPVizieR/tap/sync");
    m_sirilRemotePrimaryEdit->setText("https://zenodo.org/api/records/17988559/files/siril_cat1_healpix8_xpsamp_{chunk}.dat/content");
    m_sirilRemoteBackupEdit->setText("https://huggingface.co/datasets/siril-spcc/gaia/resolve/main/siril_cat1_healpix8_xpsamp_{chunk}.dat");
}

void PreferencesWindow::onBrowseSirilAstrometry() {
    QString dir = QFileDialog::getExistingDirectory(this, "Select Siril Astrometry Catalog Folder", m_sirilAstrometryEdit->text());
    if (!dir.isEmpty()) {
        m_sirilAstrometryEdit->setText(dir);
    }
}

void PreferencesWindow::onBrowseSirilSpccCatalog() {
    QString dir = QFileDialog::getExistingDirectory(this, "Select Siril SPCC XP Catalog Folder", m_sirilSpccCatalogEdit->text());
    if (!dir.isEmpty()) {
        m_sirilSpccCatalogEdit->setText(dir);
    }
}

void PreferencesWindow::onBrowseSirilSpccDatabase() {
    QString dir = QFileDialog::getExistingDirectory(this, "Select Siril SPCC Sensor/Filter Database Folder", m_sirilSpccDatabaseEdit->text());
    if (!dir.isEmpty()) {
        m_sirilSpccDatabaseEdit->setText(dir);
    }
}

} // namespace blastro

