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
#include <QWidget>
#include <QLineEdit>
#include <QCheckBox>
#include <QSpinBox>
#include <QDoubleSpinBox>
#include <QComboBox>
#include <QListWidget>

namespace blastro {

class PreferencesWindow : public QWidget {
    Q_OBJECT
public:
    explicit PreferencesWindow(QWidget* parent = nullptr);
    ~PreferencesWindow() override = default;

signals:
    void preferencesSaved();
    void pclPluginsCleared();

private slots:
    void onSaveClicked();
    void onBrowseModule();
    void onBrowseLib();
    void onBrowseLibrary();
    void onClearPclPlugins();
    void onBrowseTemp();
    void onBrowseAstap();
    void onBrowseSolveField();
    void onBrowseRcAstro();
    void onBrowseCliPluginFolder();
    void onAddCliPluginBinary();
    void onRemoveCliPluginBinary();
    void onBrowseStarNet();
    void onBrowseGraXpert();
    void onAddRepo();
    void onRemoveRepo();
    void onResetCatalogMirrors();
    void onBrowseSirilAstrometry();
    void onBrowseSirilSpccCatalog();
    void onBrowseSirilSpccDatabase();

private:
    QLineEdit* m_moduleEdit;
    QLineEdit* m_libEdit;
    QLineEdit* m_libraryEdit;
    QCheckBox* m_preloadChk;
    QLineEdit* m_tensorflowUrlEdit;
    QLineEdit* m_tempEdit;
    QLineEdit* m_processFolderEdit;
    QLineEdit* m_astapPathEdit;
    QLineEdit* m_solveFieldPathEdit;
    QLineEdit* m_rcAstroPathEdit;
    QLineEdit* m_rcAstroDeviceEdit;
    QLineEdit* m_cliPluginFolderEdit;
    QListWidget* m_cliPluginBinsList;
    QLineEdit* m_starNetPathEdit;
    QLineEdit* m_graXpertPathEdit;
    QCheckBox* m_graXpertGpuChk;
    QSpinBox* m_threadSpin;
    QSpinBox* m_ramSpin;
    QDoubleSpinBox* m_histLineWidthSpin;
    QCheckBox* m_interpolateZoomChk;
    QComboBox* m_defaultCfaPreviewCombo;
    QListWidget* m_reposListWidget;
    QLineEdit* m_newRepoEdit;

    // Catalogs tab
    QLineEdit* m_apassPrimaryEdit;
    QLineEdit* m_apassBackupEdit;
    QLineEdit* m_gaiaPrimaryEdit;
    QLineEdit* m_gaiaBackupEdit;
    QLineEdit* m_sirilAstrometryEdit;
    QLineEdit* m_sirilSpccCatalogEdit;
    QLineEdit* m_sirilSpccDatabaseEdit;
    QLineEdit* m_sirilRemotePrimaryEdit;
    QLineEdit* m_sirilRemoteBackupEdit;
};

} // namespace blastro
