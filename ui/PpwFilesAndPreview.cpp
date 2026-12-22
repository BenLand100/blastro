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
#include <QDir>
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

void PreprocessingWizardDialog::onAddFiles() {
    QStringList files = QFileDialog::getOpenFileNames(this, "Select astronomical image files to preprocess", "",
                                                      "Astro Images (*.fits *.fit *.fts *.fz *.xisf);;FITS Images (*.fits *.fit *.fts *.fz);;XISF Images (*.xisf)");
    if (!files.isEmpty()) {
        addFilesList(files);
    }
}

void PreprocessingWizardDialog::onAddDirectories() {
    QFileDialog dialog(this, "Select Directories to Import recursively");
    dialog.setFileMode(QFileDialog::Directory);
    dialog.setOption(QFileDialog::ShowDirsOnly, true);
    dialog.setOption(QFileDialog::DontUseNativeDialog, true);

    // Enable multiple selection in native-looking view lists
    QListView* listView = dialog.findChild<QListView*>("listView");
    if (listView) {
        listView->setSelectionMode(QAbstractItemView::ExtendedSelection);
    }
    QTreeView* treeView = dialog.findChild<QTreeView*>("treeView");
    if (treeView) {
        treeView->setSelectionMode(QAbstractItemView::ExtendedSelection);
    }

    if (dialog.exec() != QDialog::Accepted) return;

    QStringList dirs = dialog.selectedFiles();
    QStringList filepaths;
    for (const auto& dir : dirs) {
        QDirIterator it(dir, {"*.fits", "*.fit", "*.fts", "*.fz", "*.xisf", "*.FITS", "*.FIT", "*.FTS", "*.FZ", "*.XISF"}, QDir::Files, QDirIterator::Subdirectories);
        while (it.hasNext()) {
            filepaths << it.next();
        }
    }
    if (!filepaths.isEmpty()) {
        addFilesList(filepaths);
    }
}

void PreprocessingWizardDialog::addFilesList(const QStringList& filepaths) {
    int failedCount = 0;
    for (const auto& path : filepaths) {
        FitsHeaderInfo info;
        if (ImageReader::readHeaderInfoAuto(path.toStdString(), info)) {
            FileEntry entry;
            entry.filepath = path;
            entry.exposure = info.exposureTime;
            entry.filter = QString::fromStdString(info.filter);
            entry.imageType = QString::fromStdString(info.imageType);
            entry.binningX = info.binningX;
            entry.binningY = info.binningY;
            entry.width = info.width;
            entry.height = info.height;
            entry.gain = info.gain;
            entry.hasGain = info.hasGain;
            entry.objectName = QString::fromStdString(info.objectName);
            m_stagedFiles.push_back(entry);
        } else {
            ++failedCount;
            if (failedCount <= 5) {
                Logger::warning("Preprocessing", QString("Failed to read FITS/XISF header for: %1").arg(path));
            }
        }
    }
    if (failedCount > 0) {
        Logger::warning("Preprocessing", QString("Skipped %1 of %2 file(s) whose headers could not be read.")
                                             .arg(failedCount)
                                             .arg(filepaths.size()));
    }

    // Find common base path for staged files
    QString commonBase;
    if (!m_stagedFiles.empty()) {
        commonBase = QFileInfo(m_stagedFiles[0].filepath).absolutePath() + "/";
        for (size_t i = 1; i < m_stagedFiles.size(); ++i) {
            QString path = QFileInfo(m_stagedFiles[i].filepath).absolutePath() + "/";
            int len = std::min(commonBase.length(), path.length());
            int lastSlash = -1;
            for (int j = 0; j < len; ++j) {
                if (commonBase[j] != path[j]) {
                    break;
                }
                if (commonBase[j] == '/' || commonBase[j] == '\\') {
                    lastSlash = j;
                }
            }
            if (lastSlash == -1) {
                commonBase = "";
                break;
            }
            commonBase = commonBase.left(lastSlash + 1);
        }
    }

    // Refresh Files table
    m_filesTable->setSortingEnabled(false);
    m_filesTable->setRowCount(0);
    for (int i = 0; i < static_cast<int>(m_stagedFiles.size()); ++i) {
        const auto& f = m_stagedFiles[i];
        m_filesTable->insertRow(i);

        QString relPath = f.filepath;
        if (!commonBase.isEmpty() && relPath.startsWith(commonBase)) {
            relPath = relPath.mid(commonBase.length());
        }

        m_filesTable->setItem(i, 0, new QTableWidgetItem(relPath));
        m_filesTable->item(i, 0)->setToolTip(f.filepath);
        m_filesTable->item(i, 0)->setData(Qt::UserRole, f.filepath);

        m_filesTable->setItem(i, 1, new QTableWidgetItem(f.imageType));
        m_filesTable->setItem(i, 2, new QTableWidgetItem(f.filter));
        m_filesTable->setItem(i, 3, new QTableWidgetItem(QString::number(f.exposure)));
        m_filesTable->setItem(i, 4, new QTableWidgetItem(QString("%1x%2").arg(f.binningX).arg(f.binningY)));
        m_filesTable->setItem(i, 5, new QTableWidgetItem(QString::number(f.width)));
        m_filesTable->setItem(i, 6, new QTableWidgetItem(QString::number(f.height)));
        m_filesTable->setItem(i, 7, new QTableWidgetItem(f.hasGain ? QString::number(f.gain) : QString("—")));
    }
    m_filesTable->setSortingEnabled(true);
    m_filesTable->resizeColumnsToContents();

    sampleLightFrameHints();
    updatePreview();
}


void PreprocessingWizardDialog::onRemoveSelected() {
    auto selectedRanges = m_filesTable->selectedRanges();
    std::vector<int> rowsToRemove;
    for (const auto& range : selectedRanges) {
        for (int r = range.topRow(); r <= range.bottomRow(); ++r) {
            rowsToRemove.push_back(r);
        }
    }
    std::sort(rowsToRemove.rbegin(), rowsToRemove.rend());
    for (int r : rowsToRemove) {
        m_stagedFiles.erase(m_stagedFiles.begin() + r);
        m_filesTable->removeRow(r);
    }
    updatePreview();
}

void PreprocessingWizardDialog::onClearAll() {
    m_stagedFiles.clear();
    m_filesTable->setRowCount(0);
    if (m_stage1Completed) {
        onCancel();
    } else {
        updatePreview();
    }
}

void PreprocessingWizardDialog::updatePreview() {
    m_previewTree->setSortingEnabled(false);
    m_processTree->setSortingEnabled(false);
    m_previewTree->clear();
    m_processTree->clear();
    m_processFormulaText->clear();

    if (m_stagedFiles.empty()) {
        m_outPrefixEdit->clear();
        // outDir is now derived from CWD + process folder name from preferences
        return;
    }

    // Determine default prefix if not set
    if (m_outPrefixEdit->text().isEmpty() || m_outPrefixEdit->text() == "master") {
        std::map<QString, int> objectCounts;
        for (const auto& f : m_stagedFiles) {
            if (f.imageType == "Light" && !f.objectName.isEmpty()) {
                objectCounts[f.objectName]++;
            }
        }
        
        QString majorityObject = "";
        int maxCount = 0;
        for (const auto& pair : objectCounts) {
            if (pair.second > maxCount) {
                maxCount = pair.second;
                majorityObject = pair.first;
            }
        }
        
        QString prefix = majorityObject;
        
        if (prefix.isEmpty()) {
            QStringList basenames;
            for (const auto& f : m_stagedFiles) {
                if (f.imageType == "Light") {
                    basenames << QFileInfo(f.filepath).baseName();
                }
            }
            if (basenames.isEmpty()) {
                for (const auto& f : m_stagedFiles) {
                    basenames << QFileInfo(f.filepath).baseName();
                }
            }
            
            if (!basenames.isEmpty()) {
                QString first = basenames[0];
                int len = first.length();
                bool found = false;
                for (int subLen = len; subLen > 0; --subLen) {
                    for (int start = 0; start <= len - subLen; ++start) {
                        QString sub = first.mid(start, subLen);
                        bool allContain = true;
                        for (int i = 1; i < basenames.size(); ++i) {
                            if (!basenames[i].contains(sub)) {
                                allContain = false;
                                break;
                            }
                        }
                        if (allContain) {
                            prefix = sub;
                            found = true;
                            break;
                        }
                    }
                    if (found) break;
                }
            }
        }
        
        prefix = prefix.trimmed();
        while (prefix.endsWith('_') || prefix.endsWith('-') || prefix.endsWith(' ')) {
            prefix.chop(1);
        }
        
        if (prefix.isEmpty()) {
            prefix = "master";
        }
        
        m_outPrefixEdit->blockSignals(true);
        m_outPrefixEdit->setText(prefix);
        m_outPrefixEdit->blockSignals(false);
    }

    if (m_outPrefixEdit->text().isEmpty()) {
        // (out_dir now derived from CWD+prefs; nothing to auto-update here)
    }

    // Find common base path
    QString commonBase = QFileInfo(m_stagedFiles[0].filepath).absolutePath() + "/";
    for (size_t i = 1; i < m_stagedFiles.size(); ++i) {
        QString path = QFileInfo(m_stagedFiles[i].filepath).absolutePath() + "/";
        int len = std::min(commonBase.length(), path.length());
        int lastSlash = -1;
        for (int j = 0; j < len; ++j) {
            if (commonBase[j] != path[j]) {
                break;
            }
            if (commonBase[j] == '/' || commonBase[j] == '\\') {
                lastSlash = j;
            }
        }
        if (lastSlash == -1) {
            commonBase = "";
            break;
        }
        commonBase = commonBase.left(lastSlash + 1);
    }

    std::vector<std::string> bias, dark, flat, light;
    for (const auto& f : m_stagedFiles) {
        if (f.imageType == "Bias") bias.push_back(f.filepath.toStdString());
        else if (f.imageType == "Dark") dark.push_back(f.filepath.toStdString());
        else if (f.imageType == "Flat") flat.push_back(f.filepath.toStdString());
        else if (f.imageType == "Light") light.push_back(f.filepath.toStdString());
    }

    std::vector<PreprocessingGroup> groups = PreprocessingPipeline::groupFiles(
        bias, dark, flat, light, m_expToleranceSpin->value()
    );

    // Lambda helper to find matching calibration groups
    auto findGroup = [&](const std::string& type, int binX, int binY, int w, int h, double gain, const std::string& filter, double exp = -1.0) -> const PreprocessingGroup* {
        for (const auto& g : groups) {
            if (g.type != type) continue;
            if (g.binningX != binX || g.binningY != binY || g.width != w || g.height != h) continue;
            if (static_cast<int>(g.gain) != static_cast<int>(gain)) continue;
            if (!filter.empty() && g.filter != filter) continue;
            if (exp >= 0.0 && std::abs(g.exposure - exp) > m_expToleranceSpin->value()) continue;
            return &g;
        }
        return nullptr;
    };

    // Lambda helper to format and add the Input Frames node
    auto addInputFramesNode = [&](QTreeWidgetItem* parent, const std::vector<std::string>& filepaths) {
        QTreeWidgetItem* framesNode = new QTreeWidgetItem(parent);
        framesNode->setText(0, "Input Frames");
        for (const auto& f : filepaths) {
            QTreeWidgetItem* child = new QTreeWidgetItem(framesNode);
            QString relPath = QString::fromStdString(f);
            if (!commonBase.isEmpty() && relPath.startsWith(commonBase)) {
                relPath = relPath.mid(commonBase.length());
            }
            child->setText(0, relPath);
            child->setData(0, Qt::UserRole, QString::fromStdString(f));
            child->setToolTip(0, QString::fromStdString(f));
        }
    };

    // 1. Populate Groups Tree (Flat preview of groups)
    for (const auto& g : groups) {
        QTreeWidgetItem* root = new QTreeWidgetItem(m_previewTree);
        QString symbol = "📄";
        if (g.type == "Light") symbol = "◯";
        else if (g.type == "Flat") symbol = "▣";
        else if (g.type == "Dark") symbol = "⧇";
        else if (g.type == "Bias") symbol = "⧆";

        root->setText(0, QString("%1 %2 Group").arg(symbol).arg(QString::fromStdString(g.type)));
        root->setText(1, QString::number(g.filepaths.size()));
        root->setText(2, (g.type == "Light" || g.type == "Flat") ? QString::fromStdString(g.filter) : "");
        root->setText(3, QString("%1s").arg(g.exposure));
        root->setText(4, g.hasGain ? QString::number(g.gain) : QString("—"));
        root->setText(5, QString("%1x%2").arg(g.binningX).arg(g.binningY));

        for (const auto& f : g.filepaths) {
            QTreeWidgetItem* child = new QTreeWidgetItem(root);
            QString relPath = QString::fromStdString(f);
            if (!commonBase.isEmpty() && relPath.startsWith(commonBase)) {
                relPath = relPath.mid(commonBase.length());
            }
            child->setText(0, relPath);
            child->setData(0, Qt::UserRole, QString::fromStdString(f));
            child->setToolTip(0, QString::fromStdString(f));
        }
    }
    m_previewTree->collapseAll();

    // 2. Populate Process Tree (Dependency flow) and collect equations
    QStringList formulas;

    auto findBestDark = [&](const PreprocessingGroup& rawGroup) -> const PreprocessingGroup* {
        bool strict = m_strictDarkChk->isChecked();
        double tol = m_expToleranceSpin->value();
        auto searchWithGain = [&](bool requireGainMatch) -> const PreprocessingGroup* {
            const PreprocessingGroup* bestWithinTol = nullptr;
            double bestTolDiff = std::numeric_limits<double>::max();
            const PreprocessingGroup* bestLongestUnder = nullptr;
            double bestLongestExp = -1.0;

            for (const auto& g : groups) {
                if (g.type != "Dark") continue;
                if (g.binningX != rawGroup.binningX || g.binningY != rawGroup.binningY || g.width != rawGroup.width || g.height != rawGroup.height) continue;
                if (requireGainMatch && (!g.hasGain || !rawGroup.hasGain || static_cast<int>(g.gain) != static_cast<int>(rawGroup.gain))) continue;

                double diff = std::abs(g.exposure - rawGroup.exposure);
                if (diff <= tol) {
                    if (!bestWithinTol || diff < bestTolDiff - 1e-9 ||
                        (std::abs(diff - bestTolDiff) <= 1e-9 && g.exposure > bestWithinTol->exposure)) {
                        bestWithinTol = &g;
                        bestTolDiff = diff;
                    }
                } else if (!strict && g.exposure <= rawGroup.exposure + tol) {
                    if (g.exposure > bestLongestExp) {
                        bestLongestExp = g.exposure;
                        bestLongestUnder = &g;
                    }
                }
            }
            return bestWithinTol ? bestWithinTol : bestLongestUnder;
        };

        const PreprocessingGroup* exact = searchWithGain(true);
        return exact ? exact : searchWithGain(false);
    };

    auto findBias = [&](const PreprocessingGroup& rawGroup) -> const PreprocessingGroup* {
        for (const auto& g : groups) {
            if (g.type != "Bias") continue;
            if (g.binningX != rawGroup.binningX || g.binningY != rawGroup.binningY || g.width != rawGroup.width || g.height != rawGroup.height) continue;
            if (static_cast<int>(g.gain) != static_cast<int>(rawGroup.gain)) continue;
            return &g;
        }
        for (const auto& g : groups) {
            if (g.type != "Bias") continue;
            if (g.binningX != rawGroup.binningX || g.binningY != rawGroup.binningY || g.width != rawGroup.width || g.height != rawGroup.height) continue;
            return &g;
        }
        return nullptr;
    };

    for (const auto& lg : groups) {
        if (lg.type != "Light") continue;

        QTreeWidgetItem* lightNode = new QTreeWidgetItem(m_processTree);
        lightNode->setText(0, "◯ Light Group");
        lightNode->setText(1, QString::number(lg.filepaths.size()));
        lightNode->setText(2, QString::fromStdString(lg.filter));
        lightNode->setText(3, QString("%1s").arg(lg.exposure));
        lightNode->setText(4, lg.hasGain ? QString::number(lg.gain) : QString("—"));
        lightNode->setText(5, QString("%1x%2").arg(lg.binningX).arg(lg.binningY));

        // Check matching Calibration masters
        const PreprocessingGroup* matchedDark = findBestDark(lg);
        const PreprocessingGroup* matchedBias = findBias(lg);
        const PreprocessingGroup* darkMatch = nullptr;
        const PreprocessingGroup* biasMatch = nullptr;
        if (matchedDark) {
            darkMatch = matchedDark;
        } else if (matchedBias) {
            biasMatch = matchedBias;
        }

        QString equation;
        if (darkMatch) {
            equation = "Calibrated_Light = (Light - Master_Dark) / Master_Flat";
        } else if (biasMatch) {
            equation = "Calibrated_Light = (Light - Master_Bias) / Master_Flat";
        } else {
            equation = "Calibrated_Light = Light / Master_Flat";
        }
        
        formulas.append(QString("Light Group (%1, %2s, bin %3x%4, gain %5):\n  %6")
            .arg(QString::fromStdString(lg.filter))
            .arg(lg.exposure)
            .arg(lg.binningX).arg(lg.binningY)
            .arg(lg.gain)
            .arg(equation));

        // Input frames for Light group
        addInputFramesNode(lightNode, lg.filepaths);

        // Nested dark or bias
        if (darkMatch) {
            QTreeWidgetItem* darkNode = new QTreeWidgetItem(lightNode);
            darkNode->setText(0, "⧇ Master Dark");
            darkNode->setText(1, QString::number(darkMatch->filepaths.size()));
            darkNode->setText(2, "");
            darkNode->setText(3, QString("%1s").arg(darkMatch->exposure));
            darkNode->setText(4, darkMatch->hasGain ? QString::number(darkMatch->gain) : QString("—"));
            darkNode->setText(5, QString("%1x%2").arg(darkMatch->binningX).arg(darkMatch->binningY));

            addInputFramesNode(darkNode, darkMatch->filepaths);
        } else if (biasMatch) {
            QTreeWidgetItem* biasNode = new QTreeWidgetItem(lightNode);
            biasNode->setText(0, "⧆ Master Bias");
            biasNode->setText(1, QString::number(biasMatch->filepaths.size()));
            biasNode->setText(2, "");
            biasNode->setText(3, QString("%1s").arg(biasMatch->exposure));
            biasNode->setText(4, biasMatch->hasGain ? QString::number(biasMatch->gain) : QString("—"));
            biasNode->setText(5, QString("%1x%2").arg(biasMatch->binningX).arg(biasMatch->binningY));

            addInputFramesNode(biasNode, biasMatch->filepaths);
        }

        // Nested Master Flat
        const PreprocessingGroup* flatMatch = findGroup("Flat", lg.binningX, lg.binningY, lg.width, lg.height, lg.gain, lg.filter);
        if (!flatMatch) {
            for (const auto& g : groups) {
                if (g.type != "Flat") continue;
                if (g.binningX != lg.binningX || g.binningY != lg.binningY || g.width != lg.width || g.height != lg.height) continue;
                if (g.filter != lg.filter) continue;
                flatMatch = &g;
                break;
            }
        }
        if (flatMatch) {
            QTreeWidgetItem* flatNode = new QTreeWidgetItem(lightNode);
            flatNode->setText(0, "▣ Master Flat");
            flatNode->setText(1, QString::number(flatMatch->filepaths.size()));
            flatNode->setText(2, QString::fromStdString(flatMatch->filter));
            flatNode->setText(3, QString("%1s").arg(flatMatch->exposure));
            flatNode->setText(4, flatMatch->hasGain ? QString::number(flatMatch->gain) : QString("—"));
            flatNode->setText(5, QString("%1x%2").arg(flatMatch->binningX).arg(flatMatch->binningY));

            const PreprocessingGroup* matchedFlatDark = findBestDark(*flatMatch);
            const PreprocessingGroup* matchedFlatBias = findBias(*flatMatch);
            const PreprocessingGroup* flatDarkMatch = nullptr;
            const PreprocessingGroup* flatBiasMatch = nullptr;
            if (matchedFlatDark) {
                flatDarkMatch = matchedFlatDark;
            } else if (matchedFlatBias) {
                flatBiasMatch = matchedFlatBias;
            }

            QString flatEq;
            if (flatDarkMatch) {
                flatEq = "Calibrated_Flat = Flat - Master_Dark";
            } else if (flatBiasMatch) {
                flatEq = "Calibrated_Flat = Flat - Master_Bias";
            } else {
                flatEq = "Calibrated_Flat = Flat";
            }
            
            formulas.append(QString("Flat Group (%1, bin %2x%3, gain %4):\n  %5")
                .arg(QString::fromStdString(flatMatch->filter))
                .arg(flatMatch->binningX).arg(flatMatch->binningY)
                .arg(flatMatch->gain)
                .arg(flatEq));

            addInputFramesNode(flatNode, flatMatch->filepaths);

            // Flat dependencies
            if (flatDarkMatch) {
                QTreeWidgetItem* fdNode = new QTreeWidgetItem(flatNode);
                fdNode->setText(0, "⧇ Master Dark");
                fdNode->setText(1, QString::number(flatDarkMatch->filepaths.size()));
                fdNode->setText(2, "");
                fdNode->setText(3, QString("%1s").arg(flatDarkMatch->exposure));
                fdNode->setText(4, flatDarkMatch->hasGain ? QString::number(flatDarkMatch->gain) : QString("—"));
                fdNode->setText(5, QString("%1x%2").arg(flatDarkMatch->binningX).arg(flatDarkMatch->binningY));

                addInputFramesNode(fdNode, flatDarkMatch->filepaths);
            } else if (flatBiasMatch) {
                QTreeWidgetItem* fbNode = new QTreeWidgetItem(flatNode);
                fbNode->setText(0, "⧆ Master Bias");
                fbNode->setText(1, QString::number(flatBiasMatch->filepaths.size()));
                fbNode->setText(2, "");
                fbNode->setText(3, QString("%1s").arg(flatBiasMatch->exposure));
                fbNode->setText(4, flatBiasMatch->hasGain ? QString::number(flatBiasMatch->gain) : QString("—"));
                fbNode->setText(5, QString("%1x%2").arg(flatBiasMatch->binningX).arg(flatBiasMatch->binningY));

                addInputFramesNode(fbNode, flatBiasMatch->filepaths);
            }
        }
    }
    m_processFormulaText->setText(formulas.join("\n\n"));
    m_previewTree->collapseAll();
    m_processTree->collapseAll();
    m_previewTree->setSortingEnabled(true);
    m_processTree->setSortingEnabled(true);

    recomputeColumnWidths();
    updateStepsPlan("calibrate_register");
}

void PreprocessingWizardDialog::recomputeColumnWidths() {
    int maxW = this->width() / 2;
    if (maxW < 100) maxW = 400;
    
    for (int i = 0; i < 6; ++i) {
        m_previewTree->resizeColumnToContents(i);
        m_processTree->resizeColumnToContents(i);
    }
    
    if (m_previewTree->columnWidth(0) > maxW) {
        m_previewTree->setColumnWidth(0, maxW);
    }
    if (m_processTree->columnWidth(0) > maxW) {
        m_processTree->setColumnWidth(0, maxW);
    }
}


void PreprocessingWizardDialog::clearFiles() {
    onClearAll();
}

void PreprocessingWizardDialog::addInputFiles(const QStringList& filepaths) {
    if (!filepaths.isEmpty()) {
        addFilesList(filepaths);
    }
}

void PreprocessingWizardDialog::addInputDirectory(const QString& dirPath) {
    if (dirPath.isEmpty()) return;
    QStringList filepaths;
    QDirIterator it(dirPath, {"*.fits", "*.fit", "*.fts", "*.fz", "*.xisf", "*.FITS", "*.FIT", "*.FTS", "*.FZ", "*.XISF"},
                    QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        filepaths << it.next();
    }
    filepaths.sort();
    if (!filepaths.isEmpty()) {
        addFilesList(filepaths);
    }
}


void PreprocessingWizardDialog::onFileDoubleClicked(QTableWidgetItem* item) {
    if (!item) return;
    int row = item->row();
    QTableWidgetItem* pathItem = m_filesTable->item(row, 0);
    if (pathItem) {
        QString filepath = pathItem->data(Qt::UserRole).toString();
        if (filepath.isEmpty()) {
            filepath = pathItem->toolTip();
        }
        openFileAsImage(filepath);
    }
}

void PreprocessingWizardDialog::onTreeItemDoubleClicked(QTreeWidgetItem* item, int /*column*/) {
    if (!item) return;
    QString filepath = item->data(0, Qt::UserRole).toString();
    if (filepath.isEmpty()) {
        filepath = item->toolTip(0);
    }
    openFileAsImage(filepath);
}

void PreprocessingWizardDialog::openFileAsImage(const QString& filepath) {
    if (filepath.isEmpty()) return;
    QFileInfo info(filepath);
    if (!info.exists() || !info.isFile()) {
        logMessage(QString("[PPW] Cannot open file: %1 (does not exist or is not a file)").arg(filepath));
        return;
    }
    QMainWindow* mainWin = nullptr;
    QWidget* w = parentWidget();
    while (w) {
        if (auto* mw = qobject_cast<QMainWindow*>(w)) {
            mainWin = mw;
            break;
        }
        w = w->parentWidget();
    }
    if (auto* mw = qobject_cast<MainWindow*>(mainWin)) {
        mw->loadImageDirectly(filepath, info.fileName());
    }
}


} // namespace blastro
