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

#include "core/OperationHistory.h"
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <algorithm>
#include <sstream>

namespace blastro {

static std::string currentUtcTimestamp() {
    return QDateTime::currentDateTimeUtc().toString(Qt::ISODate).toStdString();
}

std::string OperationRecord::buildDefaultLabel(const std::string& kind,
                                               const std::string& name,
                                               const std::map<std::string, std::string>& params) {
    if (kind == "image_op") {
        if (name == "flip_vertical") return "Flip Vertical";
        if (name == "mirror_horizontal") return "Mirror Horizontal";
        if (name == "rotate_180") return "Rotate 180°";
        if (name == "rotate_90_cw") return "Rotate 90° CW";
        if (name == "rotate_90_ccw") return "Rotate 90° CCW";
        if (name == "crop") {
            auto ix = params.find("x"), iy = params.find("y"),
                 iw = params.find("width"), ih = params.find("height");
            if (ix != params.end() && iy != params.end() && iw != params.end() && ih != params.end()) {
                return "Crop (" + ix->second + ", " + iy->second + ", " + iw->second + "x" + ih->second + ")";
            }
            return "Crop";
        }
        return name;
    }

    if (kind == "algorithm") {
        if (name == "BackgroundExtraction") {
            std::string method = params.count("method") ? params.at("method") : "Polynomial";
            if (method == "RBF" && params.count("rbf_smoothing")) {
                return "Background Extraction (RBF, s=" + params.at("rbf_smoothing") + ")";
            }
            if (params.count("order")) {
                return "Background Extraction (" + method + ", ord=" + params.at("order") + ")";
            }
            return "Background Extraction (" + method + ")";
        }
        if (name == "Stretching") {
            std::string mode = params.count("mode") ? params.at("mode") : "ghs";
            if (mode == "ghs") return "Stretching (GHS)";
            if (mode == "histogram") return "Stretching (Histogram)";
            if (mode == "curves") return "Stretching (Curves)";
            if (mode == "autostretch") return "Stretching (Autostretch)";
            return "Stretching (" + mode + ")";
        }
        if (name == "ColorCalibration" || name == "Color Calibration") {
            std::string mode = params.count("mode") ? params.at("mode") : "auto";
            return "Color Calibration (" + mode + ")";
        }
        if (name == "RcAstro" || name == "CliPlugin") {
            auto itName = params.find("product_name");
            if (itName != params.end() && !itName->second.empty()) {
                return itName->second;
            }
            auto itProd = params.find("product");
            if (itProd != params.end() && !itProd->second.empty()) {
                return itProd->second;
            }
            return name;
        }
        if (name == "Platesolve") return "Platesolve";
        if (name == "PixelMath") return "Pixel Math";
        if (name == "Debayer") return "Debayer";
        if (name == "Calibration") return "Calibration";
        if (name == "Stacking") return "Stacking";
        return name;
    }

    if (kind == "pcl") {
        return "PCL: " + name;
    }

    return name.empty() ? "Direct Update" : name;
}

OperationRecord OperationRecord::makeAlgorithm(const std::string& name,
                                               const std::map<std::string, std::string>& params,
                                               const QJsonObject& state,
                                               const std::string& label) {
    OperationRecord rec;
    rec.kind = "algorithm";
    rec.name = (name == "Color Calibration") ? "ColorCalibration" : name;
    rec.params = params;
    rec.state = state;
    rec.timestamp = currentUtcTimestamp();
    rec.label = label.empty() ? buildDefaultLabel(rec.kind, rec.name, rec.params) : label;
    rec.replayable = true;
    return rec;
}

OperationRecord OperationRecord::makePcl(const std::string& processId,
                                         const std::map<std::string, std::string>& params,
                                         const std::string& label) {
    OperationRecord rec;
    rec.kind = "pcl";
    rec.name = processId;
    rec.params = params;
    rec.timestamp = currentUtcTimestamp();
    rec.label = label.empty() ? buildDefaultLabel(rec.kind, rec.name, rec.params) : label;
    rec.replayable = true;
    return rec;
}

OperationRecord OperationRecord::makeImageOp(const std::string& opName,
                                             const std::map<std::string, std::string>& params,
                                             const std::string& label) {
    OperationRecord rec;
    rec.kind = "image_op";
    rec.name = opName;
    rec.params = params;
    rec.timestamp = currentUtcTimestamp();
    rec.label = label.empty() ? buildDefaultLabel(rec.kind, rec.name, rec.params) : label;
    rec.replayable = true;
    return rec;
}

OperationRecord OperationRecord::makeUnknown(const std::string& label) {
    OperationRecord rec;
    rec.kind = "unknown";
    rec.name = "unknown";
    rec.label = label.empty() ? "Direct Update" : label;
    rec.timestamp = currentUtcTimestamp();
    rec.replayable = false;
    return rec;
}

std::string OperationRecord::fitsHistoryLine() const {
    // Keep FITS HISTORY lines clean printable ASCII (72-char FITS card limit handled by FitsIO)
    std::string cleanLabel;
    cleanLabel.reserve(label.size());
    for (unsigned char c : label) {
        if (c >= 0x20 && c <= 0x7E) {
            cleanLabel.push_back(static_cast<char>(c));
        } else if (c == 0xB0) {
            // Skip stray byte of UTF-8 degree symbol; handled below
        } else {
            // Replace non-ASCII with space
        }
    }
    if (cleanLabel.empty()) cleanLabel = name;
    return "BLastro: " + cleanLabel;
}

QJsonObject OperationRecord::toJson() const {
    QJsonObject obj;
    obj["kind"] = QString::fromStdString(kind);
    obj["name"] = QString::fromStdString(name);
    obj["label"] = QString::fromStdString(label);
    obj["timestamp"] = QString::fromStdString(timestamp);
    obj["replayable"] = replayable;

    QJsonObject pObj;
    for (const auto& kv : params) {
        pObj[QString::fromStdString(kv.first)] = QString::fromStdString(kv.second);
    }
    obj["params"] = pObj;

    if (!state.isEmpty()) {
        obj["state"] = state;
    }
    return obj;
}

OperationRecord OperationRecord::fromJson(const QJsonObject& obj) {
    OperationRecord rec;
    rec.kind = obj.value("kind").toString("unknown").toStdString();
    rec.name = obj.value("name").toString().toStdString();
    rec.label = obj.value("label").toString().toStdString();
    rec.timestamp = obj.value("timestamp").toString().toStdString();
    rec.replayable = obj.value("replayable").toBool(rec.kind != "unknown");

    QJsonObject pObj = obj.value("params").toObject();
    for (auto it = pObj.begin(); it != pObj.end(); ++it) {
        if (it.value().isBool()) {
            rec.params[it.key().toStdString()] = it.value().toBool() ? "true" : "false";
        } else if (it.value().isDouble()) {
            rec.params[it.key().toStdString()] = QString::number(it.value().toDouble(), 'g', 12).toStdString();
        } else {
            rec.params[it.key().toStdString()] = it.value().toString().toStdString();
        }
    }

    if (obj.contains("state") && obj.value("state").isObject()) {
        rec.state = obj.value("state").toObject();
    }

    if (rec.label.empty()) {
        rec.label = buildDefaultLabel(rec.kind, rec.name, rec.params);
    }
    return rec;
}

QJsonObject OperationRecord::toWorkflowStep(const QString& targetExpr) const {
    QJsonObject step;
    QJsonObject pObj;
    for (const auto& kv : params) {
        pObj[QString::fromStdString(kv.first)] = QString::fromStdString(kv.second);
    }

    if (kind == "algorithm") {
        step["type"] = "algorithm";
        step["name"] = QString::fromStdString(name);
        if (!targetExpr.isEmpty()) {
            step["input"] = targetExpr;
            step["output"] = targetExpr; // Apply in-place on targetExpr during workflow execution
        }
        if (name == "Stretching" && !state.isEmpty()) {
            // Embed full serialized StretchingDialog state for exact multi-channel/curves replay
            pObj["stretch_state"] = QString::fromUtf8(QJsonDocument(state).toJson(QJsonDocument::Compact));
        }
        if (!pObj.isEmpty()) {
            step["params"] = pObj;
        }
    } else if (kind == "pcl") {
        step["type"] = "pcl";
        step["process"] = QString::fromStdString(name);
        if (!targetExpr.isEmpty()) {
            step["target"] = targetExpr;
        }
        if (!pObj.isEmpty()) {
            step["params"] = pObj;
        }
    } else if (kind == "image_op") {
        step["type"] = "image_op";
        step["op"] = QString::fromStdString(name);
        if (!targetExpr.isEmpty()) {
            step["target"] = targetExpr;
        }
        if (!pObj.isEmpty()) {
            step["params"] = pObj;
        }
    }
    return step;
}

// ============================================================================
// OperationHistory
// ============================================================================

void OperationHistory::push(OperationRecord record) {
    if (m_cursor < m_entries.size()) {
        m_entries.resize(m_cursor);
    }
    if (record.timestamp.empty()) {
        record.timestamp = currentUtcTimestamp();
    }
    if (record.label.empty()) {
        record.label = OperationRecord::buildDefaultLabel(record.kind, record.name, record.params);
    }
    m_entries.push_back(std::move(record));
    m_cursor = m_entries.size();
}

void OperationHistory::rollbackLast() {
    if (m_cursor > 0 && m_cursor == m_entries.size()) {
        m_entries.pop_back();
        m_cursor = m_entries.size();
    }
}

void OperationHistory::stepUndo() {
    if (m_cursor > 0) {
        --m_cursor;
    }
}

void OperationHistory::stepRedo() {
    if (m_cursor < m_entries.size()) {
        ++m_cursor;
    }
}

void OperationHistory::clear() {
    m_entries.clear();
    m_cursor = 0;
}

std::vector<OperationRecord> OperationHistory::appliedEntries() const {
    return std::vector<OperationRecord>(m_entries.begin(), m_entries.begin() + static_cast<std::ptrdiff_t>(m_cursor));
}

OperationHistory OperationHistory::appliedClone() const {
    OperationHistory copy;
    copy.m_entries = appliedEntries();
    copy.m_cursor = copy.m_entries.size();
    return copy;
}

const OperationRecord* OperationHistory::lastApplied() const {
    if (m_cursor == 0 || m_cursor > m_entries.size()) return nullptr;
    return &m_entries[m_cursor - 1];
}

const OperationRecord* OperationHistory::nextRedo() const {
    if (m_cursor >= m_entries.size()) return nullptr;
    return &m_entries[m_cursor];
}

QJsonObject OperationHistory::toJson(bool appliedOnly) const {
    QJsonObject obj;
    obj["version"] = 1;
    size_t count = appliedOnly ? m_cursor : m_entries.size();
    obj["cursor"] = static_cast<int>(appliedOnly ? count : m_cursor);

    QJsonArray arr;
    for (size_t i = 0; i < count; ++i) {
        arr.append(m_entries[i].toJson());
    }
    obj["entries"] = arr;
    return obj;
}

OperationHistory OperationHistory::fromJson(const QJsonObject& obj) {
    OperationHistory hist;
    QJsonArray arr = obj.value("entries").toArray();
    hist.m_entries.reserve(static_cast<size_t>(arr.size()));
    for (const QJsonValue& v : arr) {
        if (v.isObject()) {
            hist.m_entries.push_back(OperationRecord::fromJson(v.toObject()));
        }
    }
    int cur = obj.value("cursor").toInt(static_cast<int>(hist.m_entries.size()));
    if (cur < 0) cur = 0;
    if (static_cast<size_t>(cur) > hist.m_entries.size()) {
        cur = static_cast<int>(hist.m_entries.size());
    }
    hist.m_cursor = static_cast<size_t>(cur);
    return hist;
}

QJsonObject OperationHistory::toWorkflowJson(const WorkflowExportOptions& opts,
                                             const std::vector<size_t>& selectedIndices) const {
    std::vector<OperationRecord> records;
    if (selectedIndices.empty()) {
        for (size_t i = 0; i < m_cursor; ++i) {
            if (m_entries[i].replayable) {
                records.push_back(m_entries[i]);
            }
        }
    } else {
        for (size_t idx : selectedIndices) {
            if (idx < m_entries.size() && m_entries[idx].replayable) {
                records.push_back(m_entries[idx]);
            }
        }
    }

    QJsonObject wf;
    wf["name"] = opts.workflowName.isEmpty() ? "Recorded Workflow" : opts.workflowName;
    wf["mode"] = "steps";

    QJsonArray topSteps;

    auto buildOpSteps = [&](const QString& targetExpr) {
        QJsonArray arr;
        for (const auto& rec : records) {
            QJsonObject step = rec.toWorkflowStep(targetExpr);
            if (!step.isEmpty()) {
                arr.append(step);
            }
        }
        return arr;
    };

    if (opts.targetMode == WorkflowExportOptions::TargetMode::SingleWorkspace) {
        QString target = opts.singleTarget.trimmed();
        if (target.isEmpty()) target = "${item}";
        QString workTarget = target;
        if (!opts.inPlace && !opts.singleTarget.trimmed().isEmpty()) {
            workTarget = target + (opts.outputSuffix.isEmpty() ? "_proc" : opts.outputSuffix);
            QJsonObject cloneStep;
            cloneStep["type"] = "image_op";
            cloneStep["op"] = "clone";
            cloneStep["target"] = target;
            cloneStep["output"] = workTarget;
            topSteps.append(cloneStep);
        }
        QJsonArray ops = buildOpSteps(workTarget);
        for (const auto& s : ops) topSteps.append(s);
    } else if (opts.targetMode == WorkflowExportOptions::TargetMode::MultiWorkspace) {
        QJsonObject loop;
        loop["type"] = "foreach";
        loop["var"] = "item";
        QJsonArray itemsArr;
        for (const QString& t : opts.workspaceTargets) {
            itemsArr.append(t);
        }
        loop["items"] = itemsArr;

        QJsonArray body;
        QString workTarget = "${item}";
        if (!opts.inPlace) {
            workTarget = QString("${item}%1").arg(opts.outputSuffix.isEmpty() ? "_proc" : opts.outputSuffix);
            QJsonObject cloneStep;
            cloneStep["type"] = "image_op";
            cloneStep["op"] = "clone";
            cloneStep["target"] = "${item}";
            cloneStep["output"] = workTarget;
            body.append(cloneStep);
        }
        QJsonArray ops = buildOpSteps(workTarget);
        for (const auto& s : ops) body.append(s);
        loop["steps"] = body;
        topSteps.append(loop);
    } else if (opts.targetMode == WorkflowExportOptions::TargetMode::WorkspaceBatch) {
        QJsonObject batchStep;
        batchStep["type"] = "batch_apply";
        batchStep["batch"] = opts.batchName;
        batchStep["in_place"] = opts.inPlace;
        batchStep["output_suffix"] = opts.outputSuffix.isEmpty() ? "_proc" : opts.outputSuffix;
        if (!opts.outputDir.isEmpty()) {
            batchStep["output_dir"] = opts.outputDir;
            batchStep["format"] = opts.outputFormat.isEmpty() ? "fits" : opts.outputFormat;
        }
        batchStep["steps"] = buildOpSteps("${item}");
        topSteps.append(batchStep);
    } else if (opts.targetMode == WorkflowExportOptions::TargetMode::DiskFiles) {
        QString suffix = opts.outputSuffix.isEmpty() ? "_proc" : opts.outputSuffix;
        QString ext = opts.outputFormat.isEmpty() ? "fits" : opts.outputFormat.toLower();
        for (int i = 0; i < opts.diskInputFiles.size(); ++i) {
            const QString& inPath = opts.diskInputFiles[i];
            QFileInfo fi(inPath);
            QString stem = fi.completeBaseName();
            QString wsName = QString("__wf_item_%1_%2").arg(i).arg(stem);
            QString outDir = opts.outputDir.isEmpty() ? fi.absolutePath() : opts.outputDir;
            QString outPath = QDir(outDir).filePath(QString("%1%2.%3").arg(stem, suffix, ext));

            QJsonObject loadStep;
            loadStep["type"] = "load";
            loadStep["path"] = inPath;
            loadStep["name"] = wsName;
            topSteps.append(loadStep);

            QJsonArray ops = buildOpSteps(wsName);
            for (const auto& s : ops) topSteps.append(s);

            QJsonObject saveStep;
            saveStep["type"] = "save";
            saveStep["input"] = wsName;
            saveStep["path"] = outPath;
            saveStep["format"] = ext;
            topSteps.append(saveStep);

            QJsonObject unloadStep;
            unloadStep["type"] = "unload";
            unloadStep["target"] = wsName;
            topSteps.append(unloadStep);
        }
    }

    wf["steps"] = topSteps;
    return wf;
}

} // namespace blastro
