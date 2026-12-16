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

#include <QObject>
#include <QString>
#include <QStringList>
#include <QJsonObject>
#include <QJsonArray>
#include <QElapsedTimer>

namespace blastro {

class MainWindow;

/// Automates end-to-end UI workflows (OSC or MONO) from raw FITS inputs
/// through PreprocessingWizardDialog (Stage 1 & Stage 2), optional
/// ColorCalibrationDialog, StretchingDialog (autostretch), and output export.
class WorkflowRunner : public QObject {
    Q_OBJECT
public:
    explicit WorkflowRunner(MainWindow* mainWindow, QObject* parent = nullptr);
    ~WorkflowRunner() override = default;

    /// Loads a workflow JSON file and starts asynchronous execution on the GUI event loop.
    bool startFromFile(const QString& jsonPath);

    /// Starts asynchronous execution from an in-memory workflow JSON object.
    bool startFromJson(const QJsonObject& spec, const QString& baseDir = QString());

signals:
    void finished(bool success, const QString& message);

private slots:
    void onPpwStage1Finished(bool success, const QString& errorMsg);
    void onPpwStage2Finished(bool success, const QString& errorMsg, const QStringList& lightMasterNames);
    void onAlgorithmRunFinished(const QString& algoName, bool success, const QString& errorMsg);

private:
    void processNextMaster();
    void finishCurrentMasterAfterColorCalib();
    void completeWorkflow(bool success, const QString& message);
    void writeReport(bool success, const QString& message);
    QString resolvePath(const QString& path) const;

    MainWindow* m_mainWindow = nullptr;
    QString m_baseDir;
    QString m_workflowName;
    QString m_mode; // "osc" or "mono"
    QString m_outputDir;
    QString m_outPrefix;
    QString m_colorCalibMode; // "none", "auto", "photometric", "spectral"
    bool m_autostretch = true;
    int m_autostretchLevel = 1;
    bool m_histogramStretch = false;
    int m_histogramStretchLevel = 1;
    bool m_saveFits = true;
    bool m_savePng = true;
    bool m_saveScreenshot = true;

    QStringList m_mastersQueue;
    int m_currentMasterIdx = 0;
    bool m_waitingForColorCalib = false;
    QJsonArray m_masterReports;
    QElapsedTimer m_timer;
    bool m_active = false;
};

} // namespace blastro
