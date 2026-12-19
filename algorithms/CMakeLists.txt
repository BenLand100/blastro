# BLastro - Astronomical Image Processing Software
# Copyright (C) 2026 Benjamin Land
#
# This program is free software: you can redistribute it and/or modify
# it under the terms of the GNU General Public License as published by
# the Free Software Foundation, either version 3 of the License, or
# (at your option) any later version.
#
# This program is distributed in the hope that it will be useful,
# but WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
# GNU General Public License for more details.
#
# You should have received a copy of the GNU General Public License
# along with this program.  If not, see <https://www.gnu.org/licenses/>.

add_library(blastro_algorithms
    Algorithm.cpp
    PixelMathAlgorithm.cpp
    StackingAlgorithm.cpp
    CalibrationAlgorithm.cpp
    StarFinder.cpp
    ConstellationMatcher.cpp
    Warping.cpp
    BackgroundExtractor.cpp
    StretchingAlgorithm.cpp
    DebayerAlgorithm.cpp
    RegisterAlgorithm.cpp
    AlignAlgorithm.cpp
    BackgroundExtractionAlgorithm.cpp
    StretchingAlgorithmWrapper.cpp
    ImageOperations.cpp
    PlatesolveAlgorithm.cpp
    PreprocessingPipeline.cpp
    StarFindingAlgorithm.cpp
    SirilCatalogReader.cpp
    SirilSpccDatabase.cpp
    ColorCalibrationAlgorithm.cpp
    RcAstroClient.cpp
    RcAstroAlgorithm.cpp
    StarNetClient.cpp
    StarNetAlgorithm.cpp
    GraXpertClient.cpp
    GraXpertAlgorithm.cpp
    SCNRAlgorithm.cpp
    ChannelOperationsAlgorithm.cpp
    RangeMaskAlgorithm.cpp
    FrameAlignmentAlgorithm.cpp
)
target_include_directories(blastro_algorithms PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(blastro_algorithms PUBLIC blastro_core blastro_io OpenMP::OpenMP_CXX Qt6::Network)
