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

#include "core/ImageBatch.h"
#include <QObject>
#include <QString>
#include <QStringList>
#include <QJsonObject>
#include <QJsonArray>
#include <QMap>
#include <QElapsedTimer>
#include <deque>

namespace blastro {

class MainWindow;

/// Automates end-to-end UI workflows (legacy PPW+post_steps schema or general
/// composable `steps` pipeline supporting load, save, ppw, algorithm, pcl,
/// foreach, if, and PresetRegistry lookups).
class WorkflowRunner : public QObject {
    Q_OBJECT
public:
    explicit WorkflowRunner(MainWindow* mainWindow, QObject* parent = nullptr);
    ~WorkflowRunner() override = default;

    /// Loads a workflow JSON file and starts asynchronous execution on the GUI event loop.
    bool startFromFile(const QString& jsonPath);

    /// Starts asynchronous execution from an in-memory workflow JSON object.
    bool startFromJson(const QJsonObject& spec, const QString& baseDir = QString());

    /// Cancels the currently running workflow after the active step finishes.
    void cancel();
    bool isRunning() const { return m_active; }

signals:
    void finished(bool success, const QString& message);
    void stepProgress(int completedSteps, int remainingSteps, const QString& description);

private slots:
    void onPpwStage1Finished(bool success, const QString& errorMsg);
    void onPpwStage2Finished(bool success, const QString& errorMsg, const QStringList& lightMasterNames);
    void onAlgorithmRunFinished(const QString& algoName, bool success, const QString& errorMsg);

private:
    // Legacy PPW+post_steps flow
    void processNextMaster();
    void finishCurrentMasterAfterColorCalib();

    // General composable `steps` pipeline engine
    void executeNextStep();
    bool executeLoadStep(const QJsonObject& step);
    bool executeSaveStep(const QJsonObject& step);
    bool executePpwStep(const QJsonObject& step);
    bool executeAlgorithmStep(const QJsonObject& step);
    bool executePclStep(const QJsonObject& step);
    bool executeImageOpStep(const QJsonObject& step);
    bool executeUnloadStep(const QJsonObject& step);
    bool executeBatchApplyStep(const QJsonObject& step);
    bool executeForeachStep(const QJsonObject& step);
    bool executeIfStep(const QJsonObject& step);
    bool evaluateCondition(const QString& cond) const;
    QString substituteVars(const QString& text) const;
    QJsonObject substituteVarsInObject(const QJsonObject& obj) const;

    void completeWorkflow(bool success, const QString& message);
    void writeReport(bool success, const QString& message);
    QString resolvePath(const QString& path) const;

    MainWindow* m_mainWindow = nullptr;
    QString m_baseDir;
    QString m_workflowName;
    QString m_mode; // "osc", "mono", or "steps"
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

    // Legacy state
    QStringList m_mastersQueue;
    int m_currentMasterIdx = 0;
    bool m_waitingForColorCalib = false;

    // Composable steps pipeline state
    bool m_stepsMode = false;
    std::deque<QJsonObject> m_stepQueue;
    QMap<QString, QString> m_vars;
    QMap<QString, QStringList> m_listVars;
    QString m_pendingPpwOutputVar;
    bool m_waitingForStepAlgo = false;
    QJsonArray m_stepReports;

    QJsonArray m_masterReports;
    QElapsedTimer m_timer;
    bool m_active = false;
    bool m_cancelRequested = false;

    // Active batch_apply state
    ImageBatchPtr m_activeSourceBatch;
    ImageBatchPtr m_activeOutputBatch;
    QString m_activeBatchSourceName;
    QString m_activeBatchOutputName;
    QString m_activeBatchOutputDir;
    QString m_activeBatchOutputFormat;
    QString m_activeBatchOutputSuffix;
    bool m_activeBatchInPlace = true;
};

} // namespace blastro
