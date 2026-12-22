cmake_minimum_required(VERSION 3.10)

# Standalone option-logic test: configures a stub project that includes only
# cmake/options.cmake, and cmake/ngtcp2.cmake for the last three cases. No host
# toolchain or third-party libraries are required.
#
# Checks:
#   1. ENABLE_UTP, ENABLE_QUIC, ENABLE_NAT_TRAVERSAL and ENABLE_IPV6 default to
#      ON, and none is in AMULE_EXPERIMENTAL_OPTIONS.
#   2. Without a core executable, QUIC stays off with a notice and the other two
#      stay on.
#   3. ENABLE_ALL_EXPERIMENTAL without a core executable configures, with QUIC
#      off and every experimental switch on.
#   4. QUIC stays on when BUILD_EVERYTHING supplies amuled.
#   5. NAT traversal with both transports off fails configure and names the way out.
#   6. ENABLE_QUIC=NO alone configures, with uTP carrying NAT traversal.
#   7. QUIC without ngtcp2 fails configure and names ENABLE_QUIC=NO.
#   8. QUIC with ngtcp2 0.12.1 fails configure, names the version found and does not send
#      the user to the packages that cannot work.
#   9. QUIC with ngtcp2 1.x but no GnuTLS crypto library fails configure and names the
#      package to install.

if (NOT DEFINED AMULE_SOURCE_DIR OR NOT DEFINED TEST_BINARY_DIR)
	message(FATAL_ERROR "AMULE_SOURCE_DIR and TEST_BINARY_DIR are required")
endif()

# ------------------------------------------------------------------
# Write a minimal CMakeLists.txt that includes only the option file and
# records the state the rest of the project would see.
# ------------------------------------------------------------------
set (_stub_dir "${TEST_BINARY_DIR}/quic-option-stub")
file(MAKE_DIRECTORY "${_stub_dir}")
file(WRITE "${_stub_dir}/CMakeLists.txt" [=[
cmake_minimum_required(VERSION 3.10)
project(QuicOptionStub LANGUAGES NONE)
include("${AMULE_SOURCE_DIR}/cmake/options.cmake")
if (PROBE_NGTCP2 AND ENABLE_QUIC)
	include("${AMULE_SOURCE_DIR}/cmake/ngtcp2.cmake")
endif()
get_directory_property(_defs COMPILE_DEFINITIONS)
file(WRITE "${CMAKE_BINARY_DIR}/probe.cmake"
	"set(probe_ENABLE_QUIC [==[${ENABLE_QUIC}]==])\n"
	"set(probe_defs [==[${_defs}]==])\n"
	"set(probe_experimental [==[${AMULE_EXPERIMENTAL_OPTIONS}]==])\n")
]=])

set (_work_dir "${TEST_BINARY_DIR}/quic-option-work")
set (_default_on ENABLE_UTP ENABLE_QUIC ENABLE_NAT_TRAVERSAL ENABLE_IPV6)

# Configures the stub in a fresh build directory with the given -D arguments.
# _env, when set, holds `cmake -E env` arguments to run the configure under.
# Sets _r, _o and _e, and on success the probe_* variables.
macro(configure_stub)
	file(REMOVE_RECURSE "${_work_dir}")
	set (_launcher)
	if (_env)
		set (_launcher "${CMAKE_COMMAND}" -E env ${_env})
	endif()
	execute_process(
		COMMAND ${_launcher} "${CMAKE_COMMAND}"
			"-DAMULE_SOURCE_DIR=${AMULE_SOURCE_DIR}"
			${ARGN}
			-S "${_stub_dir}" -B "${_work_dir}"
		RESULT_VARIABLE _r
		OUTPUT_VARIABLE _o
		ERROR_VARIABLE  _e
	)
	unset(probe_ENABLE_QUIC)
	unset(probe_defs)
	unset(probe_experimental)
	if (_r EQUAL 0)
		include("${_work_dir}/probe.cmake")
	endif()
endmacro()

# ------------------------------------------------------------------
# Case 1: default → all four on, defined, and not experimental
# ------------------------------------------------------------------
configure_stub(-DBUILD_MONOLITHIC=ON -DBUILD_DAEMON=OFF)
if (NOT _r EQUAL 0)
	message(FATAL_ERROR "Stub configure (default) failed:\n${_o}\n${_e}")
endif()
file(READ "${_work_dir}/CMakeCache.txt" _cache)
if (NOT _cache MATCHES "ENABLE_ALL_EXPERIMENTAL:BOOL=OFF")
	message(FATAL_ERROR "Default configuration did not set ENABLE_ALL_EXPERIMENTAL=OFF")
endif()
foreach (_option IN LISTS _default_on)
	if (NOT _cache MATCHES "${_option}:BOOL=ON")
		message(FATAL_ERROR "Default configuration did not set ${_option}=ON")
	endif()
	if (NOT _option IN_LIST probe_defs)
		message(FATAL_ERROR "Default configuration did not define ${_option}")
	endif()
	if (_option IN_LIST probe_experimental)
		message(FATAL_ERROR "${_option} is still in AMULE_EXPERIMENTAL_OPTIONS")
	endif()
endforeach()

# ------------------------------------------------------------------
# Case 2: default without core (no BUILD_MONOLITHIC, no BUILD_DAEMON)
#         → configures, QUIC off with a notice, uTP and NAT traversal on
# ------------------------------------------------------------------
configure_stub(-DBUILD_MONOLITHIC=OFF -DBUILD_DAEMON=OFF)
if (NOT _r EQUAL 0)
	message(FATAL_ERROR "No-core configuration failed:\n${_o}\n${_e}")
endif()
if (probe_ENABLE_QUIC OR "ENABLE_QUIC" IN_LIST probe_defs)
	message(FATAL_ERROR "No-core configuration kept QUIC on")
endif()
if (NOT _o MATCHES "ENABLE_QUIC stays OFF")
	message(FATAL_ERROR "No-core configuration left QUIC off without a notice:\n${_o}")
endif()
if (NOT "ENABLE_UTP" IN_LIST probe_defs OR NOT "ENABLE_NAT_TRAVERSAL" IN_LIST probe_defs)
	message(FATAL_ERROR "No-core configuration turned uTP or NAT traversal off")
endif()

# ------------------------------------------------------------------
# Case 3: ENABLE_ALL_EXPERIMENTAL without core
#         → configures, QUIC off, every experimental switch on
# ------------------------------------------------------------------
configure_stub(-DBUILD_MONOLITHIC=OFF -DBUILD_DAEMON=OFF -DENABLE_ALL_EXPERIMENTAL=ON)
if (NOT _r EQUAL 0)
	message(FATAL_ERROR "No-core configuration with ENABLE_ALL_EXPERIMENTAL=ON failed:\n${_o}\n${_e}")
endif()
if (probe_ENABLE_QUIC OR "ENABLE_QUIC" IN_LIST probe_defs)
	message(FATAL_ERROR "ENABLE_ALL_EXPERIMENTAL turned QUIC on in a no-core configuration")
endif()
foreach (_option IN LISTS probe_experimental)
	if (NOT _option IN_LIST probe_defs)
		message(FATAL_ERROR "ENABLE_ALL_EXPERIMENTAL did not turn ${_option} on in a no-core configuration")
	endif()
endforeach()

# ------------------------------------------------------------------
# Case 4: BUILD_EVERYTHING with BUILD_MONOLITHIC=OFF
#         → BUILD_EVERYTHING turns amuled on, so QUIC must stay on
# ------------------------------------------------------------------
configure_stub(-DBUILD_EVERYTHING=ON -DBUILD_MONOLITHIC=OFF)
if (NOT _r EQUAL 0)
	message(FATAL_ERROR "BUILD_EVERYTHING configuration failed:\n${_o}\n${_e}")
endif()
if (NOT probe_ENABLE_QUIC OR NOT "ENABLE_QUIC" IN_LIST probe_defs)
	message(FATAL_ERROR "BUILD_EVERYTHING configuration did not keep ENABLE_QUIC on")
endif()

# ------------------------------------------------------------------
# Case 5: both transports off with NAT traversal left on → fails, names the way out
# ------------------------------------------------------------------
configure_stub(-DBUILD_MONOLITHIC=ON -DENABLE_UTP=NO -DENABLE_QUIC=NO)
if (_r EQUAL 0)
	message(FATAL_ERROR "NAT traversal without a transport did not fail:\n${_o}\n${_e}")
endif()
if (NOT _e MATCHES "ENABLE_NAT_TRAVERSAL=NO")
	message(FATAL_ERROR "NAT traversal without a transport failed without its hint:\n${_o}\n${_e}")
endif()

# ------------------------------------------------------------------
# Case 6: QUIC turned off alone → configures, uTP and NAT traversal on
# ------------------------------------------------------------------
configure_stub(-DBUILD_MONOLITHIC=ON -DENABLE_QUIC=NO)
if (NOT _r EQUAL 0)
	message(FATAL_ERROR "ENABLE_QUIC=NO configuration failed:\n${_o}\n${_e}")
endif()
if ("ENABLE_QUIC" IN_LIST probe_defs OR NOT "ENABLE_UTP" IN_LIST probe_defs
	OR NOT "ENABLE_NAT_TRAVERSAL" IN_LIST probe_defs)
	message(FATAL_ERROR "ENABLE_QUIC=NO configuration defined [${probe_defs}]")
endif()

# ------------------------------------------------------------------
# Case 7: QUIC with no ngtcp2 in sight → fails, names ENABLE_QUIC=NO.
# An empty PKG_CONFIG_LIBDIR replaces pkg-config's default search path.
# ------------------------------------------------------------------
find_program(_pkg_config NAMES pkg-config pkgconf)
if (_pkg_config)
	set (_empty_pc_dir "${TEST_BINARY_DIR}/quic-option-no-pc")
	file(MAKE_DIRECTORY "${_empty_pc_dir}")
	set (_env --unset=PKG_CONFIG_PATH --unset=CMAKE_PREFIX_PATH "PKG_CONFIG_LIBDIR=${_empty_pc_dir}")
	configure_stub(-DBUILD_MONOLITHIC=ON -DPROBE_NGTCP2=ON "-DPKG_CONFIG_EXECUTABLE=${_pkg_config}")
	unset(_env)
	if (_r EQUAL 0)
		message(FATAL_ERROR "QUIC without ngtcp2 did not fail:\n${_o}\n${_e}")
	endif()
	if (NOT _e MATCHES "-DENABLE_QUIC=NO")
		message(FATAL_ERROR "QUIC without ngtcp2 failed without its hint:\n${_o}\n${_e}")
	endif()
	file(REMOVE_RECURSE "${_empty_pc_dir}")

	# Writes a fake pkg-config file. Only the version is read.
	function(fake_pc dir name version)
		file(WRITE "${dir}/${name}.pc"
			"Name: ${name}\nDescription: fake\nVersion: ${version}\nLibs:\nCflags:\n")
	endfunction()

	# ------------------------------------------------------------------
	# Case 8: ngtcp2 0.12.1, as Ubuntu 24.04 packages it → fails, names the version found and
	# not the packages that would loop back to this error. CMake wraps the message, so each
	# check matches a single word.
	# ------------------------------------------------------------------
	set (_old_pc_dir "${TEST_BINARY_DIR}/quic-option-old-ngtcp2")
	file(MAKE_DIRECTORY "${_old_pc_dir}")
	fake_pc("${_old_pc_dir}" libngtcp2 0.12.1)
	fake_pc("${_old_pc_dir}" libngtcp2_crypto_gnutls 0.12.1)
	fake_pc("${_old_pc_dir}" gnutls 3.8.0)
	set (_env --unset=PKG_CONFIG_PATH --unset=CMAKE_PREFIX_PATH "PKG_CONFIG_LIBDIR=${_old_pc_dir}")
	configure_stub(-DBUILD_MONOLITHIC=ON -DPROBE_NGTCP2=ON "-DPKG_CONFIG_EXECUTABLE=${_pkg_config}")
	unset(_env)
	if (_r EQUAL 0)
		message(FATAL_ERROR "QUIC with ngtcp2 0.12.1 did not fail:\n${_o}\n${_e}")
	endif()
	if (NOT _e MATCHES "0\\.12\\.1")
		message(FATAL_ERROR "QUIC with ngtcp2 0.12.1 failed without naming the version:\n${_o}\n${_e}")
	endif()
	if (_e MATCHES "libngtcp2-crypto-gnutls-dev")
		message(FATAL_ERROR "QUIC with ngtcp2 0.12.1 sent the user to packages that cannot work:\n${_o}\n${_e}")
	endif()
	file(REMOVE_RECURSE "${_old_pc_dir}")

	# ------------------------------------------------------------------
	# Case 9: ngtcp2 1.x without its GnuTLS crypto library → fails, and here installing the
	# package is the right advice, so the message names it.
	# ------------------------------------------------------------------
	set (_nocrypto_pc_dir "${TEST_BINARY_DIR}/quic-option-no-crypto")
	file(MAKE_DIRECTORY "${_nocrypto_pc_dir}")
	fake_pc("${_nocrypto_pc_dir}" libngtcp2 1.25.0)
	fake_pc("${_nocrypto_pc_dir}" gnutls 3.8.0)
	set (_env --unset=PKG_CONFIG_PATH --unset=CMAKE_PREFIX_PATH "PKG_CONFIG_LIBDIR=${_nocrypto_pc_dir}")
	configure_stub(-DBUILD_MONOLITHIC=ON -DPROBE_NGTCP2=ON "-DPKG_CONFIG_EXECUTABLE=${_pkg_config}")
	unset(_env)
	if (_r EQUAL 0)
		message(FATAL_ERROR "QUIC without the ngtcp2 crypto library did not fail:\n${_o}\n${_e}")
	endif()
	if (NOT _e MATCHES "libngtcp2-crypto-gnutls-dev")
		message(FATAL_ERROR "QUIC without the ngtcp2 crypto library failed without naming its package:\n${_o}\n${_e}")
	endif()
	file(REMOVE_RECURSE "${_nocrypto_pc_dir}")
else()
	message(STATUS "No pkg-config: skipped the ngtcp2 cases")
endif()

# ------------------------------------------------------------------
# Clean up scratch directories
# ------------------------------------------------------------------
file(REMOVE_RECURSE "${_stub_dir}" "${_work_dir}")
