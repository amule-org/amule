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
	message (FATAL_ERROR
		"QUIC needs ngtcp2 1.0 or newer with its GnuTLS crypto library "
		"(libngtcp2_crypto_gnutls), and GnuTLS, found through pkg-config. Install them "
		"(Debian and Ubuntu: libngtcp2-dev, libngtcp2-crypto-gnutls-dev and libgnutls28-dev), or "
		"configure with -DENABLE_QUIC=NO to build without QUIC.")
endif()

add_library (Quic::Ngtcp2 INTERFACE IMPORTED)
target_link_libraries (Quic::Ngtcp2 INTERFACE PkgConfig::NGTCP2)
