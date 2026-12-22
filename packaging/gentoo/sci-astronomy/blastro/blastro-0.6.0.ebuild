# Copyright 2026 Gentoo Authors
# Distributed under the terms of the GNU General Public License v2

EAPI=8

inherit cmake optfeature toolchain-funcs xdg

DESCRIPTION="Open-source astronomical image processing toolkit"
HOMEPAGE="https://github.com/BenLand100/blastro"
SRC_URI="https://github.com/BenLand100/blastro/archive/refs/tags/v${PV}.tar.gz -> ${P}.tar.gz"

LICENSE="GPL-3+"
SLOT="0"
KEYWORDS="~amd64 ~arm64"
IUSE="+lz4 test +tiff +zstd"
RESTRICT="!test? ( test )"

RDEPEND="
	dev-qt/qtbase:6[gui,network,widgets]
	sci-libs/cfitsio:=
	lz4? ( app-arch/lz4:= )
	tiff? ( media-libs/tiff:= )
	zstd? ( app-arch/zstd:= )
"
DEPEND="${RDEPEND}"

pkg_pretend() {
	[[ ${MERGE_TYPE} != binary ]] && tc-check-openmp
}

pkg_setup() {
	[[ ${MERGE_TYPE} != binary ]] && tc-check-openmp
}

src_configure() {
	local mycmakeargs=(
		-DBUILD_TESTING=$(usex test)
		-DBLASTRO_ENABLE_LZ4=$(usex lz4)
		-DBLASTRO_ENABLE_TIFF=$(usex tiff)
		-DBLASTRO_ENABLE_ZSTD=$(usex zstd)
	)
	cmake_src_configure
}

src_test() {
	local -x QT_QPA_PLATFORM=offscreen
	cmake_src_test
}

pkg_postinst() {
	xdg_pkg_postinst
	optfeature "local astrometric platesolving (solve-field)" sci-astronomy/astrometry
}
