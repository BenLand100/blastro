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

add_compile_definitions(BLASTRO_SOURCE_DIR="${CMAKE_SOURCE_DIR}")

# Headless algorithm & I/O unit test suites (no Qt6::Widgets / blastro_ui / blastro_pcl)
function(blastro_add_headless_test target_name source_file)
    add_executable(${target_name} ${source_file})
    target_link_libraries(${target_name} PRIVATE
        blastro_core
        blastro_io
        blastro_algorithms
        Qt6::Core
        Qt6::Gui
        Qt6::Network
        ${CCFITS_LIBRARY}
        ${CFITSIO_LIBRARY}
        OpenMP::OpenMP_CXX
    )
    add_test(NAME ${target_name} COMMAND ${target_name})
endfunction()

blastro_add_headless_test(test_registration_alignment test_registration_alignment.cpp)
blastro_add_headless_test(test_calibration_stacking   test_calibration_stacking.cpp)
blastro_add_headless_test(test_processing_algorithms  test_processing_algorithms.cpp)
blastro_add_headless_test(test_preprocessing_io       test_preprocessing_io.cpp)

# PCL UI bridge unit test (links blastro_pcl + Qt6::Widgets, runs offscreen)
add_executable(test_pcl_bridge test_pcl_bridge.cpp)
target_link_libraries(test_pcl_bridge PRIVATE
    blastro_core
    blastro_pcl
    Qt6::Core
    Qt6::Gui
    Qt6::Widgets
    ${CCFITS_LIBRARY}
    ${CFITSIO_LIBRARY}
)
add_test(NAME test_pcl_bridge COMMAND test_pcl_bridge)

# End-to-end UI workflow integration tests (OSC + MONO + ImageView offscreen rendering)
add_executable(test_ui_workflows test_ui_workflows.cpp)
target_link_libraries(test_ui_workflows PRIVATE
    blastro_core
    blastro_io
    blastro_ui
    Qt6::Core
    Qt6::Gui
    Qt6::Widgets
    ${CCFITS_LIBRARY}
    ${CFITSIO_LIBRARY}
)
add_test(NAME test_ui_workflows COMMAND test_ui_workflows $<TARGET_FILE:blastro>)

# Real-sky Platesolve + Local Siril Gaia DR3 PCC/SPCC integration test
# Uses tests/test_config.local.json when present; skips cleanly if unconfigured.
add_executable(test_pcc test_pcc.cpp)
target_link_libraries(test_pcc PRIVATE
    blastro_core
    blastro_io
    blastro_algorithms
    Qt6::Core
    Qt6::Gui
    Qt6::Network
    ${CCFITS_LIBRARY}
    ${CFITSIO_LIBRARY}
    OpenMP::OpenMP_CXX
)
add_test(NAME test_pcc COMMAND test_pcc)
