#
# This file is part of the aMule Project.
#
# Copyright (c) 2011 Werner Mahr (Vollstrecker) <amule@vollstreckernet.de>
#
# Any parts of this program contributed by third-party developers are copyrighted
# by their respective authors.
#
# This program is free software; you can redistribute it and/or modify
# it under the terms of the GNU General Public License as published by
# the Free Software Foundation; either version 3 of the License, or
# (at your option) any later version.
#
# This program is distributed in the hope that it will be useful,
# but WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
# GNU General Public License for more details.
#
# You should have received a copy of the GNU General Public License
# along with this program; if not, write to the Free Software
# Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA  02110-1301, USA
#
# This file contains the options for enabling or disabling parts of aMule, and
# sets the needed variables for them to compile
#

option (BUILD_ALC "compile aLinkCreator GUI version")
option (BUILD_ALCC "compile aLinkCreator for console")
option (BUILD_AMULECMD "compile aMule command line client")

if (UNIX)
	option (BUILD_CAS "compile C aMule Statistics")
endif()

option (BUILD_DAEMON "compile aMule daemon version")
option (BUILD_ED2K "compile aMule ed2k links handler" ON)
option (BUILD_EVERYTHING "compile all parts of aMule")
option (BUILD_FILEVIEW "compile aMule file viewer for console (EXPERIMENTAL)")
option (BUILD_MONOLITHIC "enable building of the monolithic aMule app" ON)
option (BUILD_REMOTEGUI "compile aMule remote GUI")
option (BUILD_AMULEAPI "compile aMule REST API daemon")
# BUILD_EVERYTHING used to cache this ON, so a stale value is the likely cause.
if (BUILD_WEBSERVER)
	message (FATAL_ERROR "amuleweb was removed in aMule 3.3.0. Use BUILD_AMULEAPI. "
		"Clear a cached value with -UBUILD_WEBSERVER.")
endif()
option (BUILD_WXCAS "compile aMule GUI Statistics")
option (BUILD_TESTING "Build unit tests" OFF)
option (USE_SYSTEM_PICOJSON "Use system-installed picojson instead of bundled copy" OFF)

if (PREFIX)
	set (CMAKE_INSTALL_PREFIX "${PREFIX}")
endif()

include (GNUInstallDirs)

set (PKGDATADIR "${CMAKE_INSTALL_DATADIR}/${PACKAGE}")

if (BUILD_EVERYTHING)
	set (BUILD_ALC ON CACHE BOOL "compile aLinkCreator GUI version" FORCE)
	set (BUILD_ALCC ON CACHE BOOL "compile aLinkCreator for console" FORCE)
	set (BUILD_AMULECMD ON CACHE BOOL "compile aMule command line client" FORCE)

	if (UNIX)
		set (BUILD_CAS ON CACHE BOOL "compile C aMule Statistics" FORCE)
	endif()

	set (BUILD_DAEMON ON CACHE BOOL "compile aMule daemon version" FORCE)
	set (BUILD_FILEVIEW ON CACHE BOOL "compile aMule file viewer for console (EXPERIMENTAL)" FORCE)
	set (BUILD_REMOTEGUI ON CACHE BOOL "compile aMule remote GUI" FORCE)
	set (BUILD_AMULEAPI ON CACHE BOOL "compile aMule REST API daemon" FORCE)
	set (BUILD_WXCAS ON CACHE BOOL "compile aMule GUI Statistics" FORCE)
endif()

if (BUILD_AMULECMD)
	set (NEED_LIB_EC TRUE)
	set (NEED_LIB_MULECOMMON TRUE)
	set (NEED_LIB_MULESOCKET TRUE)
	set (wx_NEED_NET TRUE)
	set (NEED_ZLIB TRUE)
endif()

if (BUILD_AMULEAPI)
	# Mirrors amulecmd's needs: EC connection, mulecommon helpers (Format,
	# MD5Sum), socket lib for CRemoteConnect. Boost.Beast is header-only
	# so we don't add a Boost component requirement; the link-side Boost
	# is already wired via the project-level `Boost_LIBRARIES` lookup.
	#
	# Hard-fail policy. `BUILD_AMULEAPI=YES` + missing dep must fail
	# at configure time, never soft-disable the target. Today the
	# guarantees come from upstream wiring:
	#   * cryptopp — `NEED_LIB_EC` (set below) implies `NEED_LIB_CRYPTO`,
	#     which includes cmake/cryptopp.cmake; that file FATAL_ERRORs
	#     on a missing `cryptlib.h`.
	#   * Boost   — `cmake/boost.cmake` runs unconditionally at the
	#     project root and uses `find_package(Boost CONFIG REQUIRED)`,
	#     which FATAL_ERRORs on miss.
	# If a future refactor breaks either chain (e.g. moves Boost
	# behind a conditional `if`), add an explicit `find_package(Boost
	# CONFIG REQUIRED)` here so amuleapi keeps fail-loud.
	set (NEED_LIB_EC TRUE)
	set (NEED_LIB_MULECOMMON TRUE)
	set (NEED_LIB_MULESOCKET TRUE)
	set (wx_NEED_NET TRUE)
	set (NEED_ZLIB TRUE)
	# Compile-time install path the daemon falls back to when
	# [Server]/StaticRoot is empty in the conf. Absolute, so a binary
	# running from /usr/local/bin (or wherever the operator put it)
	# resolves to the matching /usr/local/share/amule/amuleapi-static
	# without needing to be cwd'd at the install prefix.
	set (AMULEAPI_STATIC_DIR
		"${CMAKE_INSTALL_FULL_DATADIR}/${PACKAGE}/amuleapi-static/")
endif()

if (BUILD_CAS)
	set (BUILD_UTIL TRUE)
endif()

if (BUILD_ALCC)
	set (BUILD_UTIL TRUE)
	set (wx_NEED_BASE TRUE)
endif()

if (BUILD_ALC)
	set (BUILD_UTIL TRUE)
	set (wx_NEED_GUI TRUE)
endif()

if (BUILD_DAEMON)
	set (NEED_LIB_EC TRUE)
	set (NEED_LIB_MULEAPPCOMMON TRUE)
	set (NEED_LIB_MULECOMMON TRUE)
	set (NEED_LIB_MULESOCKET TRUE)
	set (NEED_ZLIB TRUE)
	set (wx_NEED_NET TRUE)
endif()

if (BUILD_ED2K)
	set (wx_NEED_BASE TRUE)
endif()

if (BUILD_FILEVIEW)
	set (BUILD_UTIL TRUE)
	set (NEED_LIB_CRYPTO TRUE)
	set (NEED_LIB_MULECOMMON TRUE)
	set (wx_NEED_NET TRUE)
endif()

if (BUILD_MONOLITHIC)
	set (NEED_LIB_EC TRUE)
	set (NEED_LIB_MULEAPPGUI TRUE)
	set (NEED_LIB_MULEAPPCOMMON TRUE)
	set (NEED_LIB_MULECOMMON TRUE)
	set (NEED_LIB_MULESOCKET TRUE)
	set (NEED_ZLIB TRUE)
	set (wx_NEED_ADV TRUE)
	set (wx_NEED_NET TRUE)
endif()

if (BUILD_MONOLITHIC OR BUILD_REMOTEGUI)
	set (INSTALL_SKINS TRUE)
endif()

if (BUILD_REMOTEGUI)
	set (NEED_GLIB_CHECK TRUE)
	set (NEED_LIB_EC TRUE)
	set (NEED_LIB_MULEAPPCOMMON TRUE)
	set (NEED_LIB_MULEAPPGUI TRUE)
	set (NEED_LIB_MULECOMMON TRUE)
	set (NEED_LIB_MULESOCKET TRUE)
	set (NEED_ZLIB TRUE)
	set (wx_NEED_ADV TRUE)
	set (wx_NEED_NET TRUE)
endif()

if (BUILD_WXCAS)
	set (BUILD_UTIL TRUE)
	set (wx_NEED_GUI TRUE)
	set (wx_NEED_NET TRUE)
endif()

if (NEED_LIB_EC)
	set (NEED_LIB_CRYPTO TRUE)
endif()

if (NEED_LIB_MULECOMMON OR NEED_LIB_EC)
	set (NEED_LIB TRUE)
	set (wx_NEED_BASE TRUE)
endif()

if (NEED_LIB_MULECOMMON)
	set (NEED_GLIB_CHECK TRUE)
endif()

if (NEED_LIB_MULEAPPCOMMON)
	option (ENABLE_IP2COUNTRY "compile with GeoIP IP2Country library" ON)
	# Compile the mmap file-I/O path where the platform supports it (libc
	# capability, no external dependency). Actual use is a runtime preference
	# (MMapEnabled, default OFF). Set OFF only to exclude the mmap code and its
	# SIGSEGV/SIGBUS handler entirely (e.g. sanitizer builds).
	option (ENABLE_MMAP "compile the mmap file-I/O path where supported" ON)
	option (ENABLE_NLS "enable national language support" ON)
	# wxWidgets' own catalogs ship beside aMule's where no system wx provides them: the macOS
	# bundles, the Windows install and the AppImage. A distro's wx package owns them on Linux.
	if (APPLE OR WIN32)
		set (_amule_wx_catalogs_default ON)
	else()
		set (_amule_wx_catalogs_default OFF)
	endif()
	option (BUNDLE_WX_CATALOGS "ship wxWidgets' translations with aMule's" ${_amule_wx_catalogs_default})
	unset (_amule_wx_catalogs_default)
	# Backtrace symbol resolution: ON => use libbfd for in-process
	# address→file:line resolution; OFF => fall back to
	# backtrace_symbols() for function names + an external addr2line
	# popen() for line info (MuleDebug.cpp). Off is intended for
	# environments that ship libbfd in the SDK but not in the runtime
	# (e.g. GNOME-Platform-based Flatpak builds, see #13).
	option (ENABLE_BFD "use libbfd for in-process backtrace symbol resolution" ON)
	set (NEED_LIB_MULEAPPCORE TRUE)
	set (wx_NEED_BASE TRUE)
else()
	set (ENABLE_IP2COUNTRY FALSE)
	set (ENABLE_MMAP FALSE)
	set (ENABLE_NLS FALSE)
	set (BUNDLE_WX_CATALOGS FALSE)
	set (ENABLE_BFD FALSE)
endif()

if (NEED_LIB_MULEAPPGUI)
	set (wx_NEED_GUI TRUE)
	# The log/server-info panes use wxStyledTextCtrl (Scintilla) for fast,
	# full-history scrolling; only the GUI lib pulls it in.
	set (wx_NEED_STC TRUE)
endif()

if (NEED_LIB_MULESOCKET)
	set (wx_NEED_BASE TRUE)
endif()

# boost::asio is mandatory; the remaining wxWidgets-sockets consumers are
# the daemon/GUI EC paths and the wxcas helper. Keep wx_NEED_NET on only
# when those are actually being built.
if (NOT (BUILD_DAEMON OR BUILD_MONOLITHIC OR BUILD_REMOTEGUI OR BUILD_WXCAS OR BUILD_AMULECMD OR BUILD_AMULEAPI))
	set (wx_NEED_NET FALSE)
endif()

if (wx_NEED_ADV OR wx_NEED_BASE OR wx_NEED_GUI OR wx_NEED_NET)
	set (wx_NEEDED TRUE)

	if (WIN32 AND NOT wx_NEED_BASE)
		set (wx_NEED_BASE TRUE)
	endif()
endif()

add_compile_definitions ($<$<CONFIG:DEBUG>:__DEBUG__>)

# Refuse deprecated Boost.Asio APIs. Set for EVERY target on purpose, never in
# a single source file: the macro does not only hide deprecated names, it
# switches BOOST_ASIO_SYNC_OP_VOID between void and error_code, which changes
# the return type of basic_socket::close() and its siblings. Those are weak
# inline templates, so a translation unit that disagrees with the rest still
# links -- against whichever definition the linker happened to keep -- and the
# caller then sets up the wrong ABI for the call. Defined in one .cpp, it made
# amuleapi write a returned error_code over a live socket object and abort with
# bad_weak_ptr on shutdown (issue #1214).
#
# Safe only while Asio is header-only, which it is here: nothing links a
# prebuilt Boost. If that ever changes, this has to match how that Boost was
# built, or the same mismatch returns at the library boundary.
add_compile_definitions (BOOST_ASIO_NO_DEPRECATED)

if (WIN32)
	add_compile_definitions ($<$<CONFIG:DEBUG>:wxDEBUG_LEVEL=0>)
endif (WIN32)

if (NEED_LIB_MULEAPPCOMMON)
	option (ENABLE_UPNP "enable UPnP support in aMule" ON)
endif()

# uTP over IPv4 and IPv6 in amule/amuled only: datagram framing, inbound streams and outbound
# dials, and one of the two transports NAT traversal connects over.
option (ENABLE_UTP "enable uTP: datagram framing, inbound streams and outbound dialing" ON)

# QUIC in amule/amuled only, the other NAT traversal transport. Needs ngtcp2 1.x
# with its GnuTLS crypto library; cmake/ngtcp2.cmake fails configure without it.
option (ENABLE_QUIC "compile QUIC transport support (needs ngtcp2 and GnuTLS)" ON)

# IPv6 TCP admission is intentionally separate from listener activation, which the
# AddressFamilies setting controls at runtime (dual stack by default).
option (ENABLE_IPV6 "enable native IPv6: dual-stack ed2k TCP, IPv6 dials and our IPv6 address advertised" ON)

# NAT traversal between two LowID peers, over uTP or QUIC: the punches and dials
# of ed2k-server's hole punch, the NAT callback and the Kad buddy rendezvous, and
# the login flags and keepalives the server paths need. Needs ENABLE_UTP or
# ENABLE_QUIC.
#
# 3.2.0 called it ENABLE_NATT_SERVER_COORDINATION. A build directory or script
# that still sets the old name keeps its choice the first time; once the new name
# is cached, an old value that differs is ignored with a warning. The old entry
# is removed either way, so it cannot be changed later to no effect.
if (DEFINED ENABLE_NATT_SERVER_COORDINATION)
	if (NOT DEFINED ENABLE_NAT_TRAVERSAL)
		message (DEPRECATION "ENABLE_NATT_SERVER_COORDINATION is now ENABLE_NAT_TRAVERSAL")
		set (ENABLE_NAT_TRAVERSAL ${ENABLE_NATT_SERVER_COORDINATION} CACHE BOOL
			"enable NAT traversal between LowID peers (needs ENABLE_UTP or ENABLE_QUIC)")
	elseif ((ENABLE_NATT_SERVER_COORDINATION AND NOT ENABLE_NAT_TRAVERSAL) OR
		(NOT ENABLE_NATT_SERVER_COORDINATION AND ENABLE_NAT_TRAVERSAL))
		message (WARNING "ENABLE_NATT_SERVER_COORDINATION=${ENABLE_NATT_SERVER_COORDINATION} is ignored: "
			"ENABLE_NAT_TRAVERSAL=${ENABLE_NAT_TRAVERSAL} is already set. Set ENABLE_NAT_TRAVERSAL instead.")
	endif()
	unset (ENABLE_NATT_SERVER_COORDINATION CACHE)
endif()
option (ENABLE_NAT_TRAVERSAL "enable NAT traversal between LowID peers (needs ENABLE_UTP or ENABLE_QUIC)" ON)

# Master switch for the in-app "check for a new aMule version" feature: the
# startup notification, the "Check for new version at startup" preference, and
# the About dialog's "Check for updates" button. When OFF the whole feature
# (including the CVersionCheck HTTP code) is compiled out, so nothing contacts
# GitHub and no download links are shown. Packagers shipping aMule via an OS
# package manager want OFF, so the distro's package manager owns updates.
# Standalone / portable / AppImage builds and Windows/macOS want ON.
option (ENABLE_VERSION_CHECK "compile in the in-app new-version check (startup notification + About 'Check for updates'); OFF for OS-package builds" ON)

# Master switch for the local Kad node-protection heuristics: the adaptive
# request-timeout estimate (CFastKad) and the Kad identity protections
# (CSafeKad).
#
# Independent of the KadProtocol10 runtime preference, and deliberately not
# named after a protocol version. Neither class defines a tag, an opcode or a
# packet field: they consume what the Kad protocol already carries and decide only
# what we do locally -- whether to admit a contact, whether to believe an
# answer, how long to wait before treating a request as stalled. A peer cannot
# observe whether we run them and has nothing to implement in response, so
# gating them behind a protocol-version switch would imply a wire contract that
# does not exist.
#
# OFF by default, and OFF means inert: every call site is compiled out and the
# two classes are left out of the build entirely, so a default build is the
# upstream one. Their unit tests compile the two sources directly and run
# either way, so nothing is gated out of test coverage.
#
# A plain compile definition rather than a config.h entry, so it is visible in
# the Kad headers that never see config.h.
option (ENABLE_KAD_NODE_PROTECTION "enable the local Kad node-protection heuristics: adaptive request timeouts and Kad identity protections (no wire-protocol change)" OFF)

# Every experimental switch, named once. A switch belongs here as well as in its
# own option() above, and that is the only bookkeeping adding one costs: the
# loop below defines it, and ENABLE_ALL_EXPERIMENTAL turns the whole set on, so
# no CI job has to name individual switches. The clang-tidy jobs build their
# compile database with ENABLE_ALL_EXPERIMENTAL, because a switch that is OFF is
# removed by the preprocessor and never analysed at all.
#
# Deliberately a list rather than a naming convention or a grep over ENABLE_*:
# the latter would sweep in ENABLE_UPNP, ENABLE_NLS and the rest, which are
# ordinary build options rather than unfinished features.
set (AMULE_EXPERIMENTAL_OPTIONS
	ENABLE_KAD_NODE_PROTECTION
)

option (ENABLE_ALL_EXPERIMENTAL "turn on every switch in AMULE_EXPERIMENTAL_OPTIONS at once" OFF)

foreach (experimental_option IN LISTS AMULE_EXPERIMENTAL_OPTIONS)
	# ENABLE_ALL_EXPERIMENTAL wins over an individual switch: option() leaves
	# an unset switch defined as OFF, so an explicit -DENABLE_X=NO is
	# indistinguishable from not passing it and cannot be honoured as an
	# opt-out. To build every switch but one, name the switches individually
	# and leave ENABLE_ALL_EXPERIMENTAL off.
	#
	# Nothing here writes the cache, so enabling the set for one configure
	# does not leave the individual switches ON for later ones.
	if (${experimental_option} OR ENABLE_ALL_EXPERIMENTAL)
		# The variable is set as well as the definition added, because a
		# switch may gate more than preprocessor state: ENABLE_KAD_NODE_PROTECTION
		# also selects source files in cmake/source-vars.cmake, and an if()
		# there has to see it. Directory scope, so it reaches the
		# subdirectories included after this and still never touches the cache.
		set (${experimental_option} ON)
		add_compile_definitions (${experimental_option})
	endif()
endforeach()

# Every rendezvous ends in a uTP or QUIC dial, so without either the login would announce
# NAT traversal that no path can serve.
if (ENABLE_NAT_TRAVERSAL AND NOT (ENABLE_UTP OR ENABLE_QUIC))
	message (FATAL_ERROR
		"ENABLE_NAT_TRAVERSAL=YES needs ENABLE_UTP=YES or ENABLE_QUIC=YES, because every "
		"NAT traversal path connects over uTP or QUIC. Turn one of them on, or set "
		"ENABLE_NAT_TRAVERSAL=NO.")
endif()

# QUIC compiles only into amule and amuled, so a build with neither, such as a remote
# GUI build, needs no ngtcp2. Checked here rather than next to its option(), because
# BUILD_EVERYTHING turns BUILD_DAEMON on above. NAT traversal stays on: the EC code
# the remote GUI and amulecmd share reads its tags.
if (ENABLE_QUIC AND NOT (BUILD_MONOLITHIC OR BUILD_DAEMON))
	message (STATUS "ENABLE_QUIC stays OFF: no target in this build uses it")
	set (ENABLE_QUIC OFF)
endif()

foreach (network_option ENABLE_UTP ENABLE_QUIC ENABLE_NAT_TRAVERSAL ENABLE_IPV6)
	if (${network_option})
		add_compile_definitions (${network_option})
	endif()
endforeach()

option(ENABLE_MEDIA_PROBE "Build the bundled media metadata helper" ON)
# The helper is internal, not a command: installs keep it out of PATH in libexec, and the core
# finds it there relative to its own folder. Bundles put it next to the core instead.
if (ENABLE_MEDIA_PROBE AND (BUILD_DAEMON OR BUILD_MONOLITHIC))
	set (AMULE_MEDIA_PROBE ON)
	if (NOT WIN32)
		set (AMULE_MEDIA_PROBE_INSTALL_DIR "${CMAKE_INSTALL_LIBEXECDIR}/amule")
		file (RELATIVE_PATH AMULE_MEDIA_PROBE_RELPATH "${CMAKE_INSTALL_FULL_BINDIR}"
			"${CMAKE_INSTALL_FULL_LIBEXECDIR}/amule/amule-media-probe")
	endif()
endif()

# Which lines and branches tests and lab runs reach (docs/INSTALL.md, "Coverage"). Every target is
# instrumented. add_link_options() needs CMake 3.13, so the linker flags are appended.
option (ENABLE_COVERAGE "instrument for coverage: Clang source-based, or GCC --coverage" OFF)
if (ENABLE_COVERAGE)
	if (CMAKE_CXX_COMPILER_ID MATCHES "Clang")
		set (AMULE_COVERAGE_COMPILE_FLAGS -fprofile-instr-generate -fcoverage-mapping)
		set (AMULE_COVERAGE_LINK_FLAGS "-fprofile-instr-generate")
	elseif (CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
		set (AMULE_COVERAGE_COMPILE_FLAGS --coverage)
		set (AMULE_COVERAGE_LINK_FLAGS "--coverage")
	else()
		message (FATAL_ERROR "ENABLE_COVERAGE needs Clang or GCC, not ${CMAKE_CXX_COMPILER_ID}")
	endif()
	add_compile_options (${AMULE_COVERAGE_COMPILE_FLAGS})
	add_compile_definitions (AMULE_COVERAGE)
	foreach (linker_flags CMAKE_EXE_LINKER_FLAGS CMAKE_SHARED_LINKER_FLAGS CMAKE_MODULE_LINKER_FLAGS)
		string (APPEND ${linker_flags} " ${AMULE_COVERAGE_LINK_FLAGS}")
	endforeach()
	list (JOIN AMULE_COVERAGE_COMPILE_FLAGS " " coverage_flags)
	message (STATUS "Coverage instrumentation: ${coverage_flags}")
endif()
