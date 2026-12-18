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

#include "ui/ChannelOperationsDialog.h"
#include "ui/WorkspaceArea.h"
#include "ui/WorkspaceImageWindow.h"
#include "algorithms/ChannelOperationsAlgorithm.h"
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QLabel>
#include <QPushButton>
#include <QMessageBox>
#include <QHideEvent>

namespace blastro {

ChannelOperationsDialog::ChannelOperationsDialog(WorkspaceRegistry& workspace, QWidget* parent)
    : AlgorithmDialog(workspace, parent) {

    setWindowTitle("Channel Split & Recombination");

    QVBoxLayout* mainLayout = new QVBoxLayout(this);
    mainLayout->setContentsMargins(15, 15, 15, 15);
    mainLayout->setSpacing(12);

    m_tabs = new QTabWidget(this);

    // -------------------------------------------------------------------------
    // Tab 1: Split RGB / CFA
    // -------------------------------------------------------------------------
    {
        QWidget* splitTab = new QWidget(this);
        QVBoxLayout* tabLayout = new QVBoxLayout(splitTab);
        tabLayout->setContentsMargins(10, 12, 10, 10);
        tabLayout->setSpacing(10);

        QFormLayout* form = new QFormLayout();
        form->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);
        form->setFormAlignment(Qt::AlignLeft | Qt::AlignTop);
        form->setSpacing(8);

        m_splitModeCombo = new QComboBox(splitTab);
        m_splitModeCombo->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        m_splitModeCombo->addItem("Split RGB -> R, G, B", "split_rgb");
        m_splitModeCombo->addItem("Split CFA -> R, G1, G2, B", "split_cfa");
        form->addRow("Split Mode:", m_splitModeCombo);

        m_splitInputCombo = new QComboBox(splitTab);
        m_splitInputCombo->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        form->addRow("Input Image:", m_splitInputCombo);

        m_bayerPatternCombo = new QComboBox(splitTab);
        m_bayerPatternCombo->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        m_bayerPatternCombo->addItems({"RGGB", "BGGR", "GRBG", "GBRG"});
        form->addRow("Bayer Pattern:", m_bayerPatternCombo);

        m_extractLumChk = new QCheckBox("Also Extract Luminance (_L)", splitTab);
        m_extractLumChk->setChecked(false);
        form->addRow("", m_extractLumChk);

        m_splitPrefixEdit = new QLineEdit(splitTab);
        m_splitPrefixEdit->setPlaceholderText("Defaults to input image name");
        form->addRow("Output Prefix:", m_splitPrefixEdit);

        tabLayout->addLayout(form);
        tabLayout->addStretch(1);
        m_tabs->addTab(splitTab, "Split");

        connect(m_splitModeCombo, qOverload<int>(&QComboBox::currentIndexChanged),
                this, &ChannelOperationsDialog::onSplitModeChanged);
        connect(m_splitInputCombo, &QComboBox::currentTextChanged, this, [this](const QString& text) {
            if (!text.isEmpty()) {
                m_splitPrefixEdit->setText(text);
            }
        });
    }

    // -------------------------------------------------------------------------
    // Tab 2: LRGB Combination
    // -------------------------------------------------------------------------
    {
        QWidget* lrgbTab = new QWidget(this);
        QVBoxLayout* tabLayout = new QVBoxLayout(lrgbTab);
        tabLayout->setContentsMargins(10, 12, 10, 10);
        tabLayout->setSpacing(10);

        QFormLayout* form = new QFormLayout();
        form->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);
        form->setFormAlignment(Qt::AlignLeft | Qt::AlignTop);
        form->setSpacing(8);

        auto makeChannelRow = [&](QComboBox*& combo, QDoubleSpinBox*& spin, const QString& label) {
            QHBoxLayout* row = new QHBoxLayout();
            combo = new QComboBox(lrgbTab);
            combo->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
            spin = new QDoubleSpinBox(lrgbTab);
            spin->setRange(0.0, 5.0);
            spin->setSingleStep(0.05);
            spin->setDecimals(2);
            spin->setValue(1.0);
            spin->setPrefix("×");
            row->addWidget(combo, 1);
            row->addWidget(spin);
            form->addRow(label, row);
        };

        makeChannelRow(m_rCombo, m_wRSpin, "Red (R):");
        makeChannelRow(m_gCombo, m_wGSpin, "Green (G):");
        makeChannelRow(m_bCombo, m_wBSpin, "Blue (B):");

        QHBoxLayout* lumRow = new QHBoxLayout();
        m_lCombo = new QComboBox(lrgbTab);
        m_lCombo->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        m_lWeightSpin = new QDoubleSpinBox(lrgbTab);
        m_lWeightSpin->setRange(0.0, 1.0);
        m_lWeightSpin->setSingleStep(0.05);
        m_lWeightSpin->setDecimals(2);
        m_lWeightSpin->setValue(1.0);
        m_lWeightSpin->setToolTip("Luminance blend weight (0 = RGB only, 1 = full L replacement)");
        lumRow->addWidget(m_lCombo, 1);
        lumRow->addWidget(m_lWeightSpin);
        form->addRow("Luminance (L):", lumRow);

        m_satSpin = new QDoubleSpinBox(lrgbTab);
        m_satSpin->setRange(0.0, 3.0);
        m_satSpin->setSingleStep(0.05);
        m_satSpin->setDecimals(2);
        m_satSpin->setValue(1.0);
        form->addRow("Saturation:", m_satSpin);

        QHBoxLayout* fitRow = new QHBoxLayout();
        m_lrgbLinearFitChk = new QCheckBox("Linear Fit Channels to:", lrgbTab);
        m_lrgbLinearFitChk->setChecked(false);
        m_lrgbFitRefCombo = new QComboBox(lrgbTab);
        m_lrgbFitRefCombo->addItems({"G", "R", "B", "L"});
        m_lrgbFitRefCombo->setEnabled(false);
        fitRow->addWidget(m_lrgbLinearFitChk);
        fitRow->addWidget(m_lrgbFitRefCombo);
        fitRow->addStretch(1);
        form->addRow("Channel Matching:", fitRow);

        m_lrgbOutputEdit = new QLineEdit("LRGB_combined", lrgbTab);
        form->addRow("Output Name:", m_lrgbOutputEdit);

        tabLayout->addLayout(form);
        tabLayout->addStretch(1);
        m_tabs->addTab(lrgbTab, "LRGB Combine");

        connect(m_lrgbLinearFitChk, &QCheckBox::toggled, m_lrgbFitRefCombo, &QComboBox::setEnabled);
        connect(m_lrgbLinearFitChk, &QCheckBox::toggled, this, &ChannelOperationsDialog::schedulePreview);
        connect(m_lrgbFitRefCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, &ChannelOperationsDialog::schedulePreview);
        connect(m_rCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, &ChannelOperationsDialog::schedulePreview);
        connect(m_gCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, &ChannelOperationsDialog::schedulePreview);
        connect(m_bCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, &ChannelOperationsDialog::schedulePreview);
        connect(m_lCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, &ChannelOperationsDialog::schedulePreview);
        connect(m_wRSpin, qOverload<double>(&QDoubleSpinBox::valueChanged), this, &ChannelOperationsDialog::schedulePreview);
        connect(m_wGSpin, qOverload<double>(&QDoubleSpinBox::valueChanged), this, &ChannelOperationsDialog::schedulePreview);
        connect(m_wBSpin, qOverload<double>(&QDoubleSpinBox::valueChanged), this, &ChannelOperationsDialog::schedulePreview);
        connect(m_lWeightSpin, qOverload<double>(&QDoubleSpinBox::valueChanged), this, &ChannelOperationsDialog::schedulePreview);
        connect(m_satSpin, qOverload<double>(&QDoubleSpinBox::valueChanged), this, &ChannelOperationsDialog::schedulePreview);
    }

    // -------------------------------------------------------------------------
    // Tab 3: Narrowband Palette Mixer (SHO / HOO / Foraxx / Custom)
    // -------------------------------------------------------------------------
    {
        QWidget* nbTab = new QWidget(this);
        QVBoxLayout* tabLayout = new QVBoxLayout(nbTab);
        tabLayout->setContentsMargins(10, 12, 10, 10);
        tabLayout->setSpacing(10);

        QFormLayout* form = new QFormLayout();
        form->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);
        form->setFormAlignment(Qt::AlignLeft | Qt::AlignTop);
        form->setSpacing(8);

        m_paletteCombo = new QComboBox(nbTab);
        m_paletteCombo->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        m_paletteCombo->addItem("SHO (Hubble Palette)", "sho");
        m_paletteCombo->addItem("HOO (Bicolor)", "hoo");
        m_paletteCombo->addItem("Foraxx (Dynamic Narrowband)", "foraxx");
        m_paletteCombo->addItem("HOS", "hos");
        m_paletteCombo->addItem("OHS", "ohs");
        m_paletteCombo->addItem("Custom Matrix", "custom");
        form->addRow("Palette:", m_paletteCombo);

        m_siiCombo = new QComboBox(nbTab);
        m_siiCombo->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        form->addRow("SII (Optional):", m_siiCombo);

        m_haCombo = new QComboBox(nbTab);
        m_haCombo->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        form->addRow("Ha:", m_haCombo);

        m_oiiiCombo = new QComboBox(nbTab);
        m_oiiiCombo->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        form->addRow("OIII:", m_oiiiCombo);

        m_nbLumCombo = new QComboBox(nbTab);
        m_nbLumCombo->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        form->addRow("Luminance (Optional):", m_nbLumCombo);

        QGroupBox* matGroup = new QGroupBox("Channel Mixing Matrix", nbTab);
        QGridLayout* grid = new QGridLayout(matGroup);
        grid->setSpacing(6);
        grid->addWidget(new QLabel("SII", matGroup),  0, 1, Qt::AlignCenter);
        grid->addWidget(new QLabel("Ha", matGroup),   0, 2, Qt::AlignCenter);
        grid->addWidget(new QLabel("OIII", matGroup), 0, 3, Qt::AlignCenter);

        const char* rowLabels[3] = {"R =", "G =", "B ="};
        for (int r = 0; r < 3; ++r) {
            grid->addWidget(new QLabel(rowLabels[r], matGroup), r + 1, 0, Qt::AlignRight);
            for (int c = 0; c < 3; ++c) {
                auto* sp = new QDoubleSpinBox(matGroup);
                sp->setRange(0.0, 2.0);
                sp->setSingleStep(0.05);
                sp->setDecimals(2);
                sp->setValue(r == c ? 1.0 : 0.0);
                m_matSpins[r * 3 + c] = sp;
                grid->addWidget(sp, r + 1, c + 1);
                connect(sp, qOverload<double>(&QDoubleSpinBox::valueChanged), this, [this]() {
                    if (m_paletteCombo->currentData().toString() != "custom") {
                        m_paletteCombo->blockSignals(true);
                        int idx = m_paletteCombo->findData("custom");
                        if (idx >= 0) m_paletteCombo->setCurrentIndex(idx);
                        m_paletteCombo->blockSignals(false);
                    }
                    schedulePreview();
                });
            }
        }

        m_nbLinearFitChk = new QCheckBox("Linear Fit Channels to Ha", nbTab);
        m_nbLinearFitChk->setChecked(false);
        form->addRow("Channel Matching:", m_nbLinearFitChk);

        m_nbSatSpin = new QDoubleSpinBox(nbTab);
        m_nbSatSpin->setRange(0.0, 3.0);
        m_nbSatSpin->setSingleStep(0.05);
        m_nbSatSpin->setDecimals(2);
        m_nbSatSpin->setValue(1.0);
        form->addRow("Saturation:", m_nbSatSpin);

        m_nbOutputEdit = new QLineEdit("SHO_mixed", nbTab);
        form->addRow("Output Name:", m_nbOutputEdit);

        tabLayout->addLayout(form);
        tabLayout->addWidget(matGroup);
        tabLayout->addStretch(1);
        m_tabs->addTab(nbTab, "Narrowband Mixer");

        connect(m_paletteCombo, qOverload<int>(&QComboBox::currentIndexChanged),
                this, &ChannelOperationsDialog::onPaletteChanged);
        connect(m_siiCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, &ChannelOperationsDialog::schedulePreview);
        connect(m_haCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, &ChannelOperationsDialog::schedulePreview);
        connect(m_oiiiCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, &ChannelOperationsDialog::schedulePreview);
        connect(m_nbLumCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, &ChannelOperationsDialog::schedulePreview);
        connect(m_nbLinearFitChk, &QCheckBox::toggled, this, &ChannelOperationsDialog::schedulePreview);
        connect(m_nbSatSpin, qOverload<double>(&QDoubleSpinBox::valueChanged), this, &ChannelOperationsDialog::schedulePreview);
    }

    mainLayout->addWidget(m_tabs, 1);

    QHBoxLayout* previewLayout = new QHBoxLayout();
    m_previewChk = new QCheckBox("Live Preview (on active image window)", this);
    m_previewChk->setChecked(false);
    previewLayout->addWidget(m_previewChk);
    previewLayout->addStretch(1);
    mainLayout->addLayout(previewLayout);

    QHBoxLayout* btnLayout = new QHBoxLayout();
    btnLayout->addStretch(1);

    QPushButton* closeBtn = new QPushButton("Close", this);
    connect(closeBtn, &QPushButton::clicked, this, &AlgorithmDialog::onClose);
    btnLayout->addWidget(closeBtn);

    QPushButton* applyBtn = new QPushButton("Apply", this);
    applyBtn->setObjectName("primaryButton");
    connect(applyBtn, &QPushButton::clicked, this, &ChannelOperationsDialog::onApplyClicked);
    btnLayout->addWidget(applyBtn);

    mainLayout->addLayout(btnLayout);

    m_previewTimer = new QTimer(this);
    m_previewTimer->setSingleShot(true);
    m_previewTimer->setInterval(100);
    connect(m_previewTimer, &QTimer::timeout, this, &ChannelOperationsDialog::updatePreview);

    connect(m_previewChk, &QCheckBox::toggled, this, [this](bool checked) {
        if (checked) {
            updatePreview();
        } else {
            clearPreview();
        }
    });
    connect(m_tabs, &QTabWidget::currentChanged, this, [this](int idx) {
        m_previewChk->setEnabled(idx != 0);
        if (idx == 0) {
            clearPreview();
        } else if (m_previewChk->isChecked()) {
            schedulePreview();
        }
    });

    m_previewChk->setEnabled(false);
    onSplitModeChanged();
    onPaletteChanged();
    refreshWorkspaceElements();
}

ChannelOperationsDialog::~ChannelOperationsDialog() {
    clearPreview();
}

void ChannelOperationsDialog::hideEvent(QHideEvent* event) {
    clearPreview();
    AlgorithmDialog::hideEvent(event);
}

void ChannelOperationsDialog::populateImageCombo(QComboBox* combo, bool wantRGB, bool allowNone) {
    if (!combo) return;
    QString prev = combo->currentData().toString();
    combo->blockSignals(true);
    combo->clear();
    if (allowNone) {
        combo->addItem("(None)", "");
    }
    for (const auto& name : m_workspace.elementNames()) {
        WorkspaceElement elem = m_workspace.getElement(name);
        bool match = wantRGB ? std::holds_alternative<RGBImagePtr>(elem)
                             : std::holds_alternative<GrayscaleImagePtr>(elem);
        if (match) {
            QString qName = QString::fromStdString(name);
            combo->addItem(qName, qName);
        }
    }
    int idx = combo->findData(prev);
    if (idx >= 0) {
        combo->setCurrentIndex(idx);
    } else if (combo->count() > 0) {
        combo->setCurrentIndex(0);
    }
    combo->blockSignals(false);
}

void ChannelOperationsDialog::refreshWorkspaceElements() {
    bool isSplitRGB = (m_splitModeCombo->currentData().toString() == "split_rgb");
    populateImageCombo(m_splitInputCombo, isSplitRGB, false);
    if (!m_splitInputCombo->currentText().isEmpty() && m_splitPrefixEdit->text().isEmpty()) {
        m_splitPrefixEdit->setText(m_splitInputCombo->currentText());
    }

    populateImageCombo(m_rCombo, false, false);
    populateImageCombo(m_gCombo, false, false);
    populateImageCombo(m_bCombo, false, false);
    populateImageCombo(m_lCombo, false, true);

    populateImageCombo(m_siiCombo, false, true);
    populateImageCombo(m_haCombo, false, true);
    populateImageCombo(m_oiiiCombo, false, true);
    populateImageCombo(m_nbLumCombo, false, true);
}

void ChannelOperationsDialog::onSplitModeChanged() {
    bool isCFA = (m_splitModeCombo->currentData().toString() == "split_cfa");
    m_bayerPatternCombo->setEnabled(isCFA);
    m_extractLumChk->setEnabled(!isCFA);
    populateImageCombo(m_splitInputCombo, !isCFA, false);
    if (!m_splitInputCombo->currentText().isEmpty()) {
        m_splitPrefixEdit->setText(m_splitInputCombo->currentText());
    }
}

void ChannelOperationsDialog::onPaletteChanged() {
    QString pal = m_paletteCombo->currentData().toString();
    bool isForaxx = (pal == "foraxx");
    if (!isForaxx && pal != "custom") {
        auto mat = ChannelOperationsAlgorithm::presetMatrix(pal.toStdString());
        for (int i = 0; i < 9; ++i) {
            m_matSpins[i]->blockSignals(true);
            m_matSpins[i]->setValue(mat[i]);
            m_matSpins[i]->blockSignals(false);
        }
        m_nbOutputEdit->setText(pal.toUpper() + "_mixed");
    } else if (isForaxx) {
        m_nbOutputEdit->setText("Foraxx_mixed");
    }
    for (int i = 0; i < 9; ++i) {
        m_matSpins[i]->setEnabled(!isForaxx);
    }
    schedulePreview();
}

void ChannelOperationsDialog::schedulePreview() {
    if (m_previewChk && m_previewChk->isChecked() && m_tabs->currentIndex() != 0) {
        m_previewTimer->start();
    }
}

void ChannelOperationsDialog::updatePreview() {
    if (!m_previewChk || !m_previewChk->isChecked()) return;
    int tab = m_tabs->currentIndex();
    if (tab == 0) return;

    WorkspaceImageWindow* win = nullptr;
    if (m_trackedSub) {
        win = qobject_cast<WorkspaceImageWindow*>(m_trackedSub->widget());
    }
    if (!win) {
        win = getActiveImageWindow();
        if (win) {
            if (auto* mdi = findWorkspaceArea()) {
                for (auto* sub : mdi->subWindowList()) {
                    if (qobject_cast<WorkspaceImageWindow*>(sub->widget()) == win) {
                        m_trackedSub = sub;
                        break;
                    }
                }
            }
        }
    }
    if (!win) return;

    auto fetchGray = [&](QComboBox* combo) -> GrayscaleImagePtr {
        QString name = combo->currentData().toString();
        if (name.isEmpty()) return nullptr;
        std::string s = name.toStdString();
        if (!m_workspace.contains(s)) return nullptr;
        auto elem = m_workspace.getElement(s);
        return std::holds_alternative<GrayscaleImagePtr>(elem) ? std::get<GrayscaleImagePtr>(elem) : nullptr;
    };

    try {
        RGBImagePtr preview;
        if (tab == 1) {
            auto r = fetchGray(m_rCombo);
            auto g = fetchGray(m_gCombo);
            auto b = fetchGray(m_bCombo);
            auto l = fetchGray(m_lCombo);
            if (!r || !g || !b) return;
            preview = ChannelOperationsAlgorithm::combineLRGB(
                r, g, b, l,
                m_wRSpin->value(), m_wGSpin->value(), m_wBSpin->value(),
                m_lWeightSpin->value(), m_satSpin->value(),
                m_lrgbLinearFitChk->isChecked(),
                m_lrgbFitRefCombo->currentText().toStdString());
        } else if (tab == 2) {
            auto sii  = fetchGray(m_siiCombo);
            auto ha   = fetchGray(m_haCombo);
            auto oiii = fetchGray(m_oiiiCombo);
            auto l    = fetchGray(m_nbLumCombo);
            if (!sii && !ha && !oiii) return;
            std::array<double, 9> mat{};
            for (int i = 0; i < 9; ++i) mat[i] = m_matSpins[i]->value();
            preview = ChannelOperationsAlgorithm::mixNarrowband(
                sii, ha, oiii,
                m_paletteCombo->currentData().toString().toStdString(),
                mat, m_nbLinearFitChk->isChecked(),
                l, 1.0, m_nbSatSpin->value());
        }
        if (preview) {
            win->setPreviewImage(preview);
        }
    } catch (...) {
        // Ignore transient dimension mismatches while user is still picking channel combos
    }
}

void ChannelOperationsDialog::onApplyClicked() {
    clearPreview();
    auto cfg = getConfig();
    std::string mode = cfg["mode"];

    if (mode == "split_rgb" || mode == "split_cfa") {
        if (cfg["input_name"].empty()) {
            QMessageBox::warning(this, "Channel Split", "Please select an input image to split.");
            return;
        }
    } else if (mode == "combine_lrgb") {
        if (cfg["r_name"].empty() || cfg["g_name"].empty() || cfg["b_name"].empty()) {
            QMessageBox::warning(this, "LRGB Combine", "Please select R, G, and B grayscale images.");
            return;
        }
    } else if (mode == "palette_mix") {
        if (cfg["sii_name"].empty() && cfg["ha_name"].empty() && cfg["oiii_name"].empty()) {
            QMessageBox::warning(this, "Narrowband Mixer", "Please select at least one narrowband channel.");
            return;
        }
    }

    emit algorithmExecuted(algorithmName(), cfg);
}

std::map<std::string, std::string> ChannelOperationsDialog::getConfig() const {
    std::map<std::string, std::string> cfg;
    int tab = m_tabs->currentIndex();
    if (tab == 0) {
        cfg["mode"] = m_splitModeCombo->currentData().toString().toStdString();
        cfg["input_name"] = m_splitInputCombo->currentData().toString().toStdString();
        cfg["output_name"] = m_splitPrefixEdit->text().trimmed().toStdString();
        cfg["bayer_pattern"] = m_bayerPatternCombo->currentText().toStdString();
        cfg["extract_luminance"] = m_extractLumChk->isChecked() ? "true" : "false";
    } else if (tab == 1) {
        cfg["mode"] = "combine_lrgb";
        cfg["r_name"] = m_rCombo->currentData().toString().toStdString();
        cfg["g_name"] = m_gCombo->currentData().toString().toStdString();
        cfg["b_name"] = m_bCombo->currentData().toString().toStdString();
        cfg["l_name"] = m_lCombo->currentData().toString().toStdString();
        cfg["w_r"] = std::to_string(m_wRSpin->value());
        cfg["w_g"] = std::to_string(m_wGSpin->value());
        cfg["w_b"] = std::to_string(m_wBSpin->value());
        cfg["l_weight"] = std::to_string(m_lWeightSpin->value());
        cfg["saturation"] = std::to_string(m_satSpin->value());
        cfg["linear_fit"] = m_lrgbLinearFitChk->isChecked() ? "true" : "false";
        cfg["linear_fit_ref"] = m_lrgbFitRefCombo->currentText().toStdString();
        cfg["output_name"] = m_lrgbOutputEdit->text().trimmed().toStdString();
    } else {
        cfg["mode"] = "palette_mix";
        cfg["palette"] = m_paletteCombo->currentData().toString().toStdString();
        cfg["sii_name"] = m_siiCombo->currentData().toString().toStdString();
        cfg["ha_name"] = m_haCombo->currentData().toString().toStdString();
        cfg["oiii_name"] = m_oiiiCombo->currentData().toString().toStdString();
        cfg["l_name"] = m_nbLumCombo->currentData().toString().toStdString();
        cfg["r_sii"]  = std::to_string(m_matSpins[0]->value());
        cfg["r_ha"]   = std::to_string(m_matSpins[1]->value());
        cfg["r_oiii"] = std::to_string(m_matSpins[2]->value());
        cfg["g_sii"]  = std::to_string(m_matSpins[3]->value());
        cfg["g_ha"]   = std::to_string(m_matSpins[4]->value());
        cfg["g_oiii"] = std::to_string(m_matSpins[5]->value());
        cfg["b_sii"]  = std::to_string(m_matSpins[6]->value());
        cfg["b_ha"]   = std::to_string(m_matSpins[7]->value());
        cfg["b_oiii"] = std::to_string(m_matSpins[8]->value());
        cfg["linear_fit"] = m_nbLinearFitChk->isChecked() ? "true" : "false";
        cfg["saturation"] = std::to_string(m_nbSatSpin->value());
        cfg["output_name"] = m_nbOutputEdit->text().trimmed().toStdString();
    }
    return cfg;
}

bool ChannelOperationsDialog::hasActivePreview() const {
    return m_previewChk && m_previewChk->isChecked();
}

void ChannelOperationsDialog::clearPreview() {
    if (m_previewTimer) m_previewTimer->stop();
    WorkspaceImageWindow* win = nullptr;
    if (m_trackedSub) {
        win = qobject_cast<WorkspaceImageWindow*>(m_trackedSub->widget());
    } else {
        win = getActiveImageWindow();
    }
    if (m_previewChk) {
        m_previewChk->blockSignals(true);
        m_previewChk->setChecked(false);
        m_previewChk->blockSignals(false);
    }
    if (win) {
        win->restoreOriginalImage();
    }
    m_trackedSub = nullptr;
}

QMdiSubWindow* ChannelOperationsDialog::getTargetWindow() const {
    return m_trackedSub;
}

QJsonObject ChannelOperationsDialog::serializeState() const {
    QJsonObject obj;
    obj["tab_index"] = m_tabs->currentIndex();
    obj["split_mode"] = m_splitModeCombo->currentData().toString();
    obj["bayer_pattern"] = m_bayerPatternCombo->currentText();
    obj["extract_luminance"] = m_extractLumChk->isChecked();
    obj["w_r"] = m_wRSpin->value();
    obj["w_g"] = m_wGSpin->value();
    obj["w_b"] = m_wBSpin->value();
    obj["l_weight"] = m_lWeightSpin->value();
    obj["saturation"] = m_satSpin->value();
    obj["lrgb_linear_fit"] = m_lrgbLinearFitChk->isChecked();
    obj["lrgb_fit_ref"] = m_lrgbFitRefCombo->currentText();
    obj["palette"] = m_paletteCombo->currentData().toString();
    obj["nb_linear_fit"] = m_nbLinearFitChk->isChecked();
    obj["nb_saturation"] = m_nbSatSpin->value();
    return obj;
}

void ChannelOperationsDialog::restoreState(const QJsonObject& obj) {
    if (obj.contains("tab_index")) m_tabs->setCurrentIndex(obj["tab_index"].toInt());
    if (obj.contains("split_mode")) {
        int idx = m_splitModeCombo->findData(obj["split_mode"].toString());
        if (idx >= 0) m_splitModeCombo->setCurrentIndex(idx);
    }
    if (obj.contains("bayer_pattern")) {
        int idx = m_bayerPatternCombo->findText(obj["bayer_pattern"].toString());
        if (idx >= 0) m_bayerPatternCombo->setCurrentIndex(idx);
    }
    if (obj.contains("extract_luminance")) m_extractLumChk->setChecked(obj["extract_luminance"].toBool());
    if (obj.contains("w_r")) m_wRSpin->setValue(obj["w_r"].toDouble());
    if (obj.contains("w_g")) m_wGSpin->setValue(obj["w_g"].toDouble());
    if (obj.contains("w_b")) m_wBSpin->setValue(obj["w_b"].toDouble());
    if (obj.contains("l_weight")) m_lWeightSpin->setValue(obj["l_weight"].toDouble());
    if (obj.contains("saturation")) m_satSpin->setValue(obj["saturation"].toDouble());
    if (obj.contains("lrgb_linear_fit")) m_lrgbLinearFitChk->setChecked(obj["lrgb_linear_fit"].toBool());
    if (obj.contains("lrgb_fit_ref")) {
        int idx = m_lrgbFitRefCombo->findText(obj["lrgb_fit_ref"].toString());
        if (idx >= 0) m_lrgbFitRefCombo->setCurrentIndex(idx);
    }
    if (obj.contains("palette")) {
        int idx = m_paletteCombo->findData(obj["palette"].toString());
        if (idx >= 0) m_paletteCombo->setCurrentIndex(idx);
    }
    if (obj.contains("nb_linear_fit")) m_nbLinearFitChk->setChecked(obj["nb_linear_fit"].toBool());
    if (obj.contains("nb_saturation")) m_nbSatSpin->setValue(obj["nb_saturation"].toDouble());
}

} // namespace blastro
