# Makes the system ngtcp2 QUIC stack available as Quic::Ngtcp2.
# Included when ENABLE_QUIC is on and amule or amuled is built.

find_package (PkgConfig REQUIRED)
pkg_check_modules (NGTCP2 IMPORTED_TARGET
	libngtcp2>=1.0.0
	libngtcp2_crypto_gnutls
	gnutls
)
# QUIC is on by default, so a missing ngtcp2 names the way out as well as the packages.
if (NOT NGTCP2_FOUND)
	# Ubuntu 24.04 packages ngtcp2 0.12, so the install advice below would loop back to this
	# error. Probe without a minimum version to tell "too old" apart from "missing".
	pkg_check_modules (NGTCP2_ANY QUIET libngtcp2)
	if (NGTCP2_ANY_FOUND AND NGTCP2_ANY_VERSION VERSION_LESS 1.0.0)
		message (FATAL_ERROR
			"QUIC needs ngtcp2 1.0 or newer, and pkg-config finds ${NGTCP2_ANY_VERSION}. The system "
			"packages are too old on this distribution (Ubuntu 24.04 packages 0.12): build ngtcp2 "
			"from its release tarball as described under Requirements in docs/INSTALL.md, or "
			"configure with -DENABLE_QUIC=NO to build without QUIC.")
	endif()
	message (FATAL_ERROR
		"QUIC needs ngtcp2 1.0 or newer with its GnuTLS crypto library "
		"(libngtcp2_crypto_gnutls), and GnuTLS, found through pkg-config. Install them "
		"(Debian and Ubuntu: libngtcp2-dev, libngtcp2-crypto-gnutls-dev and libgnutls28-dev), or "
		"configure with -DENABLE_QUIC=NO to build without QUIC.")
endif()

add_library (Quic::Ngtcp2 INTERFACE IMPORTED)
target_link_libraries (Quic::Ngtcp2 INTERFACE PkgConfig::NGTCP2)
