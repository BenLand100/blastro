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

add_library(blastro_io
    ImageReader.cpp
    ImageWriter.cpp
    QtImageIO.cpp
    TiffIO.cpp
    FitsIO.cpp
    XisfIO.cpp
)
target_include_directories(blastro_io PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(blastro_io PUBLIC blastro_core Qt6::Gui ${CCFITS_LIBRARY} ${CFITSIO_LIBRARY} OpenMP::OpenMP_CXX)

# Optional libtiff for native 8/16/32-bit float TIFF read/write
find_package(TIFF QUIET)
if(TIFF_FOUND)
    target_compile_definitions(blastro_io PRIVATE BLASTRO_HAS_LIBTIFF)
    target_link_libraries(blastro_io PRIVATE TIFF::TIFF)
endif()

# Optional LZ4 and Zstd support for compressed XISF payloads
find_library(LZ4_LIBRARY lz4)
find_path(LZ4_INCLUDE_DIR lz4.h)
if(LZ4_LIBRARY AND LZ4_INCLUDE_DIR)
    target_compile_definitions(blastro_io PRIVATE BLASTRO_HAS_LZ4)
    target_include_directories(blastro_io PRIVATE ${LZ4_INCLUDE_DIR})
    target_link_libraries(blastro_io PRIVATE ${LZ4_LIBRARY})
endif()

find_library(ZSTD_LIBRARY zstd)
find_path(ZSTD_INCLUDE_DIR zstd.h)
if(ZSTD_LIBRARY AND ZSTD_INCLUDE_DIR)
    target_compile_definitions(blastro_io PRIVATE BLASTRO_HAS_ZSTD)
    target_include_directories(blastro_io PRIVATE ${ZSTD_INCLUDE_DIR})
    target_link_libraries(blastro_io PRIVATE ${ZSTD_LIBRARY})
endif()
