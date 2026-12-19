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
#include "Algorithm.h"
#include "core/ImageBatch.h"
#include <vector>

namespace blastro {

class StackingAlgorithm : public Algorithm {
public:
    StackingAlgorithm() = default;
    ~StackingAlgorithm() override = default;

    std::string name() const override { return "Stacking"; }
    bool supportsMask() const override { return false; }
    void execute(WorkspaceRegistry& workspace, 
                 const std::map<std::string, std::string>& config, 
                 ProgressCallback progress = nullptr) override;

    // Select the best normalization/metadata reference frame among selectedIndices:
    // prefers highest SNR (tie-breaking on lower skyBackground, then lower FWHM),
    // falling back to zero-offset registered frame, lowest skyBackground, or selectedIndices[0].
    static int selectReferenceFrame(const ImageBatchPtr& batch, const std::vector<int>& selectedIndices);

    // Compute normalized per-frame quality weights for selectedIndices.
    // weighting: "none", "noise", "snr", "fwhm", "psf_signal".
    // If precomputedNoises is non-null and has size == selectedIndices.size(),
    // those noise estimates are reused directly without re-reading frames from disk.
    static std::vector<double> computeFrameWeights(const ImageBatchPtr& batch,
                                                   const std::vector<int>& selectedIndices,
                                                   const std::string& weighting,
                                                   bool isRGB,
                                                   const std::vector<double>* precomputedNoises = nullptr);
};

} // namespace blastro
