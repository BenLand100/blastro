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

cmake_minimum_required(VERSION 3.16)
project(BLastro
    VERSION 0.6.6
    DESCRIPTION "Astronomical Image Processing Software"
    HOMEPAGE_URL "https://github.com/BenLand100/blastro"
    LANGUAGES CXX
)

include(GNUInstallDirs)

option(BUILD_TESTING "Build unit and integration tests" ON)
option(BLASTRO_ENABLE_TIFF "Enable native libtiff support for 8/16/32-bit float TIFF I/O" ON)
option(BLASTRO_ENABLE_LZ4 "Enable LZ4 compression support for XISF files" ON)
option(BLASTRO_ENABLE_ZSTD "Enable Zstd compression support for XISF files" ON)
option(BLASTRO_MACOS_BUNDLE "Build BLastro as a macOS .app bundle" OFF)
option(BLASTRO_WIN32_GUI "Build Windows executable as a GUI subsystem app (hides console window)" ON)

# Export compile_commands.json for language servers / indexing
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
add_compile_definitions(BLASTRO_VERSION="${PROJECT_VERSION}")


# Configure RPATH to look in relative lib/ directory at runtime
set(CMAKE_SKIP_BUILD_RPATH FALSE)
set(CMAKE_BUILD_WITH_INSTALL_RPATH FALSE)
set(CMAKE_INSTALL_RPATH_USE_LINK_PATH TRUE)

if(UNIX AND NOT APPLE)
    # $ORIGIN/lib works if run from the parent directory of lib, and $ORIGIN/../lib works if run from bin/
    # We escape the $ to prevent CMake from evaluating it as a CMake variable.
    set(CMAKE_INSTALL_RPATH "\$ORIGIN/lib:\$ORIGIN/../lib")
    set(CMAKE_BUILD_RPATH "\$ORIGIN/lib:\$ORIGIN/../lib")
elseif(APPLE)
    set(CMAKE_INSTALL_RPATH "@executable_path/lib:@executable_path/../lib")
    set(CMAKE_BUILD_RPATH "@executable_path/lib:@executable_path/../lib")
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(MSVC)
    add_compile_options(/W4)
else()
    add_compile_options(-Wall -Wextra)
endif()
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_AUTOUIC ON)

find_package(Qt6 COMPONENTS Core Gui Widgets Network REQUIRED)

# Help Apple Clang locate Homebrew libomp on macOS when OpenMP_ROOT isn't set
if(APPLE AND NOT DEFINED OpenMP_ROOT)
    foreach(_omp_prefix "/opt/homebrew/opt/libomp" "/usr/local/opt/libomp")
        if(EXISTS "${_omp_prefix}/include/omp.h")
            list(PREPEND CMAKE_PREFIX_PATH "${_omp_prefix}")
            set(OpenMP_ROOT "${_omp_prefix}")
            break()
        endif()
    endforeach()
endif()
find_package(OpenMP REQUIRED)

# Locate cfitsio (prefer CMake config package if available, else fall back to library/header search)
find_package(cfitsio CONFIG QUIET)
if(TARGET cfitsio::cfitsio)
    set(CFITSIO_LIBRARY cfitsio::cfitsio)
    set(CFITSIO_INCLUDE_DIR "")
else()
    find_library(CFITSIO_LIBRARY cfitsio REQUIRED)
    find_path(CFITSIO_INCLUDE_DIR fitsio.h REQUIRED)
endif()

include_directories(
    ${CMAKE_SOURCE_DIR}
    ${CMAKE_SOURCE_DIR}/thirdparty
    ${CFITSIO_INCLUDE_DIR}
)

add_subdirectory(core)
add_subdirectory(pcl)
add_subdirectory(io)
add_subdirectory(algorithms)
add_subdirectory(ui)

set(BLASTRO_APP_SOURCES main.cpp ui/resources.qrc)

if(WIN32 AND EXISTS "${CMAKE_SOURCE_DIR}/packaging/windows/blastro.ico")
    list(APPEND BLASTRO_APP_SOURCES packaging/windows/blastro.rc)
endif()

if(APPLE AND BLASTRO_MACOS_BUNDLE)
    set(MACOSX_BUNDLE_ICON_FILE "BLastro.icns")
    if(EXISTS "${CMAKE_SOURCE_DIR}/packaging/macos/BLastro.icns")
        set(BLASTRO_MACOS_ICON "${CMAKE_SOURCE_DIR}/packaging/macos/BLastro.icns")
        set_source_files_properties(${BLASTRO_MACOS_ICON} PROPERTIES MACOSX_PACKAGE_LOCATION "Resources")
        list(APPEND BLASTRO_APP_SOURCES ${BLASTRO_MACOS_ICON})
    endif()
    add_executable(blastro MACOSX_BUNDLE ${BLASTRO_APP_SOURCES})
    configure_file(
        "${CMAKE_SOURCE_DIR}/packaging/macos/Info.plist.in"
        "${CMAKE_CURRENT_BINARY_DIR}/Info.plist"
        @ONLY
    )
    set_target_properties(blastro PROPERTIES
        OUTPUT_NAME "BLastro"
        MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_BINARY_DIR}/Info.plist"
    )
else()
    add_executable(blastro ${BLASTRO_APP_SOURCES})
    if(WIN32 AND BLASTRO_WIN32_GUI)
        set_target_properties(blastro PROPERTIES WIN32_EXECUTABLE TRUE)
    endif()
endif()

target_link_libraries(blastro PRIVATE
    blastro_core
    blastro_pcl
    blastro_io
    blastro_algorithms
    blastro_ui
    Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Network
    ${CFITSIO_LIBRARY}
    OpenMP::OpenMP_CXX
)

# ------------------------------------------------------------------------------
# Install rules
# ------------------------------------------------------------------------------
install(TARGETS blastro
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
    BUNDLE DESTINATION .
)

if(UNIX AND NOT APPLE)
    string(TIMESTAMP BLASTRO_BUILD_DATE "%Y-%m-%d" UTC)
    configure_file(
        "${CMAKE_SOURCE_DIR}/packaging/linux/io.github.benland100.blastro.metainfo.xml.in"
        "${CMAKE_CURRENT_BINARY_DIR}/io.github.benland100.blastro.metainfo.xml"
        @ONLY
    )
    install(FILES packaging/linux/blastro.desktop
        DESTINATION ${CMAKE_INSTALL_DATADIR}/applications
    )
    install(FILES "${CMAKE_CURRENT_BINARY_DIR}/io.github.benland100.blastro.metainfo.xml"
        DESTINATION ${CMAKE_INSTALL_DATADIR}/metainfo
    )
    foreach(_icon_size 16 32 48 64 128 256 512)
        install(FILES ui/icons/blastro_icon_${_icon_size}.png
            DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/${_icon_size}x${_icon_size}/apps
            RENAME blastro.png
        )
    endforeach()
    install(FILES LICENSE README.md
        DESTINATION ${CMAKE_INSTALL_DOCDIR}
    )
endif()

# ------------------------------------------------------------------------------
# CPack packaging metadata (used for Linux .deb and .tar.gz releases)
# ------------------------------------------------------------------------------
set(CPACK_PACKAGE_NAME "blastro")
set(CPACK_PACKAGE_VENDOR "Benjamin Land")
set(CPACK_PACKAGE_CONTACT "Benjamin Land <https://github.com/BenLand100/blastro>")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "Open-source astronomical image processing toolkit")
set(CPACK_PACKAGE_DESCRIPTION
    "BLastro is an open-source astronomical image processing toolkit built with C++17, Qt6, and OpenMP. It supports end-to-end processing of OSC and Monochrome astrophotography data including calibration, debayering, registration, drizzle stacking, background extraction, stretching, color calibration, and PixelMath."
)
set(CPACK_PACKAGE_VERSION "${PROJECT_VERSION}")
set(CPACK_RESOURCE_FILE_LICENSE "${CMAKE_SOURCE_DIR}/LICENSE")
set(CPACK_DEBIAN_PACKAGE_SECTION "science")
set(CPACK_DEBIAN_PACKAGE_HOMEPAGE "https://github.com/BenLand100/blastro")
set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS ON)
set(CPACK_DEBIAN_PACKAGE_RECOMMENDS "astrometry.net")
set(CPACK_DEBIAN_FILE_NAME DEB-DEFAULT)
include(CPack)

if(BUILD_TESTING)
    enable_testing()
    add_subdirectory(tests)
endif()
