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

#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <map>
#include <string>
#include <vector>

namespace blastro {

/// Represents a single recorded image-processing operation with its canonical,
/// target-agnostic parameters so it can be inspected, persisted, and replayed
/// as a composable WorkflowRunner step.
struct OperationRecord {
    std::string kind;       // "algorithm", "pcl", "image_op", "unknown"
    std::string name;       // Canonical name, e.g. "BackgroundExtraction", "BlurXTerminator", "crop"
    std::string label;      // Human-readable summary for UI and FITS HISTORY cards
    std::string timestamp;  // ISO-8601 UTC timestamp
    std::map<std::string, std::string> params; // Target-agnostic canonical parameter map
    QJsonObject state;      // Optional structured state (e.g. multi-channel StretchingDialog state)
    bool replayable = true;

    static OperationRecord makeAlgorithm(const std::string& name,
                                         const std::map<std::string, std::string>& params,
                                         const QJsonObject& state = QJsonObject(),
                                         const std::string& label = "");
    static OperationRecord makePcl(const std::string& processId,
                                   const std::map<std::string, std::string>& params,
                                   const std::string& label = "");
    static OperationRecord makeImageOp(const std::string& opName,
                                       const std::map<std::string, std::string>& params = {},
                                       const std::string& label = "");
    static OperationRecord makeUnknown(const std::string& label = "Direct Update");

    static std::string buildDefaultLabel(const std::string& kind,
                                         const std::string& name,
                                         const std::map<std::string, std::string>& params);

    /// Concise single-line string suitable for FITS HISTORY cards.
    std::string fitsHistoryLine() const;

    /// Serializes this record to JSON.
    QJsonObject toJson() const;

    /// Deserializes a record from JSON.
    static OperationRecord fromJson(const QJsonObject& obj);

    /// Converts this record into a WorkflowRunner composable `steps` entry targeting `targetExpr`.
    QJsonObject toWorkflowStep(const QString& targetExpr = "${item}") const;
};

struct WorkflowExportOptions {
    enum class TargetMode {
        SingleWorkspace,
        MultiWorkspace,
        WorkspaceBatch,
        DiskFiles
    };

    QString workflowName = "Recorded Workflow";
    TargetMode targetMode = TargetMode::SingleWorkspace;
    QString singleTarget;           // Workspace element name (or empty to use "${item}" template)
    QStringList workspaceTargets;   // For MultiWorkspace
    QString batchName;              // For WorkspaceBatch
    QStringList diskInputFiles;     // For DiskFiles
    QString outputDir;              // For DiskFiles (and optional export for WorkspaceBatch)
    QString outputSuffix = "_proc";
    QString outputFormat = "fits";  // "fits", "xisf", "png"
    bool inPlace = true;            // For workspace targets: false clones to <name><suffix> first
};

/// Ordered linear history of OperationRecords with an active cursor separating
/// applied (undoable) entries [0..cursor-1] from undone (redoable) entries [cursor..size-1].
class OperationHistory {
public:
    OperationHistory() = default;

    /// Appends a new operation at the cursor, truncating any redo tail.
    void push(OperationRecord record);

    /// Removes the most recently pushed operation (e.g. when an async op fails).
    void rollbackLast();

    bool canUndo() const { return m_cursor > 0; }
    bool canRedo() const { return m_cursor < m_entries.size(); }

    void stepUndo();
    void stepRedo();
    void clear();

    size_t size() const { return m_entries.size(); }
    size_t cursor() const { return m_cursor; }
    bool empty() const { return m_entries.empty(); }

    const std::vector<OperationRecord>& entries() const { return m_entries; }
    std::vector<OperationRecord> appliedEntries() const;

    /// Returns a copy containing only the currently applied entries [0..cursor).
    OperationHistory appliedClone() const;

    const OperationRecord* lastApplied() const;
    const OperationRecord* nextRedo() const;

    /// Serializes history to JSON (versioned). If `appliedOnly` is true, omits undone redo tail.
    QJsonObject toJson(bool appliedOnly = false) const;

    /// Deserializes history from JSON.
    static OperationHistory fromJson(const QJsonObject& obj);

    /// Compiles selected applied entries (or all replayable applied entries if `selectedIndices`
    /// is empty) into a composable WorkflowRunner JSON object (`mode: "steps"`).
    QJsonObject toWorkflowJson(const WorkflowExportOptions& opts,
                               const std::vector<size_t>& selectedIndices = {}) const;

private:
    std::vector<OperationRecord> m_entries;
    size_t m_cursor = 0;
};

} // namespace blastro
