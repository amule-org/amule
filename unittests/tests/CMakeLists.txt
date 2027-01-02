# CI picks a test's time budget by label (.github/workflows/ccpp.yml): unlabelled tests get
# 10 s, "slow" 60 s, "integration" 300 s, and "reverify" runs in a step of its own. Label a
# test next to its add_test, so adding one never touches the workflow.

# The visible filter summary must follow effective rules, including saved but disabled options.
add_executable (FilterSelectionSummaryTest FilterSelectionSummaryTest.cpp)
target_include_directories (FilterSelectionSummaryTest PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries (FilterSelectionSummaryTest muleunit mulecommon)
add_test (NAME FilterSelectionSummaryTest COMMAND FilterSelectionSummaryTest)

# Shared log rendering and the wx event envelope, without a running daemon.
add_executable (LogRecordTest
	LogRecordTest.cpp
	${CMAKE_SOURCE_DIR}/src/LoggerConsole.cpp
)
target_include_directories (LogRecordTest PRIVATE
	${CMAKE_BINARY_DIR} ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/src/include
)
target_link_libraries (LogRecordTest muleunit mulecommon)
add_test (NAME LogRecordTest COMMAND LogRecordTest)

# Exercise the actual file writer and EC reader without starting a daemon.
add_executable (LogFileReplayTest
	LogFileReplayTest.cpp
	${CMAKE_SOURCE_DIR}/src/Logger.cpp
)
target_compile_definitions (LogFileReplayTest PRIVATE AMULE_DAEMON)
target_include_directories (LogFileReplayTest PRIVATE
	${CMAKE_BINARY_DIR} ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/src/include
)
target_link_libraries (LogFileReplayTest muleunit mulecommon)
add_test (NAME LogFileReplayTest COMMAND LogFileReplayTest)

# Test the real logging macros in both build types, without MULEUNIT replacements.
foreach (logger_test IN ITEMS LoggerRuntimeTest LoggerConsoleRuntimeTest)
	if (logger_test STREQUAL "LoggerRuntimeTest")
		set (logger_source Logger.cpp)
	else ()
		set (logger_source LoggerConsole.cpp)
	endif ()
	add_executable (${logger_test}
		LoggerRuntimeTest.cpp
		${CMAKE_SOURCE_DIR}/src/${logger_source}
	)
	target_compile_definitions (${logger_test} PRIVATE AMULE_DAEMON wxUSE_GUI=0)
	if (logger_test STREQUAL "LoggerConsoleRuntimeTest")
		target_compile_definitions (${logger_test} PRIVATE LOGGER_CONSOLE_TEST)
	endif ()
	target_include_directories (${logger_test} PRIVATE
		${CMAKE_BINARY_DIR} ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/src/include
		${CMAKE_SOURCE_DIR}/src/libs ${CMAKE_BINARY_DIR}/src/libs
		${CMAKE_BINARY_DIR}/src/libs/ec/cpp
	)
	target_link_libraries (${logger_test} PRIVATE mulecommon wxWidgets::BASE)
	add_test (NAME ${logger_test} COMMAND ${logger_test})
endforeach ()

# A muleunit test of one source file plus any production sources it needs.
function (add_muleunit_test name)
	add_executable (${name} ${name}.cpp ${ARGN})
	target_include_directories (${name} PRIVATE
		${CMAKE_BINARY_DIR} ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/src/include
	)
	target_link_libraries (${name} muleunit mulecommon)
	add_test (NAME ${name} COMMAND ${name})
endfunction ()

# Bounded header recognition used before opening or previewing a media file.
add_muleunit_test (MediaExecutableSignatureTest)
add_muleunit_test (SensitiveShareSelectionTest)

# Which socket errors mean a silent peer, on each platform.
add_muleunit_test (SocketErrorsTest)
target_link_libraries (SocketErrorsTest ${Boost_LIBRARIES})

# Forwarding-capability seam shared by the real CEC_Prefs_Packet constructor (emission)
# and its CLIENT_GUI apply path (decoding), exercised against the real ec library.
# See ECPcpCapabilityTest.cpp for the seam contract.
add_executable (ECPcpCapabilityTest ECPcpCapabilityTest.cpp
	# As for ECIdDiffTest: libec.a references DoECLogLine / theLogger
	# unconditionally in Debug, so the no-op definitions have to be linked in.
	${CMAKE_SOURCE_DIR}/src/LoggerConsole.cpp
)
target_include_directories (ECPcpCapabilityTest PRIVATE
	${CMAKE_BINARY_DIR} ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/src/include
	${CMAKE_SOURCE_DIR}/src/libs ${CMAKE_BINARY_DIR}/src/libs
	${CMAKE_BINARY_DIR}/src/libs/ec/cpp
)
target_link_libraries (ECPcpCapabilityTest muleunit ec mulecommon)
add_test (NAME ECPcpCapabilityTest COMMAND ECPcpCapabilityTest)

# The NAT-T transport capability tags, against the real ec library, as above.
add_executable (ECNatTCapabilityTest ECNatTCapabilityTest.cpp
	${CMAKE_SOURCE_DIR}/src/LoggerConsole.cpp
)
target_include_directories (ECNatTCapabilityTest PRIVATE
	${CMAKE_BINARY_DIR} ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/src/include
	${CMAKE_SOURCE_DIR}/src/libs ${CMAKE_BINARY_DIR}/src/libs
	${CMAKE_BINARY_DIR}/src/libs/ec/cpp
)
target_link_libraries (ECNatTCapabilityTest muleunit ec mulecommon)
add_test (NAME ECNatTCapabilityTest COMMAND ECNatTCapabilityTest)

# The PCP application target gate: the same condition RequestIPv6Pinholes applies.
add_muleunit_test (PCPApplicationPolicyTest)
add_muleunit_test (PCPProtocolTest ${CMAKE_SOURCE_DIR}/src/PCPProtocol.cpp)
if (WIN32)
	# PCPApplicationPolicyTest links Asio address parsing, which needs WinSock on Windows.
	target_link_libraries (PCPApplicationPolicyTest ws2_32)
endif ()
add_muleunit_test (PCPGatewayTest ${CMAKE_SOURCE_DIR}/src/PCPGateway.cpp
	${CMAKE_SOURCE_DIR}/src/NetworkInterfaces.cpp)
if (WIN32)
	# Native Windows route lookup needs the IP Helper API; Asio socket helpers need WinSock.
	target_link_libraries (PCPGatewayTest iphlpapi ws2_32)
endif ()
add_muleunit_test (PCPClientTest ${CMAKE_SOURCE_DIR}/src/PCPClient.cpp
	${CMAKE_SOURCE_DIR}/src/PCPProtocol.cpp)
target_link_libraries (PCPClientTest CRYPTOPP::CRYPTOPP ${Boost_LIBRARIES})
set_tests_properties (PCPClientTest PROPERTIES LABELS "slow")

# Asynchronous PCP target reconciliation through injected discovery and client seams.
add_muleunit_test (PCPManagerTest ${CMAKE_SOURCE_DIR}/src/PCPManager.cpp
	${CMAKE_SOURCE_DIR}/src/PCPClient.cpp ${CMAKE_SOURCE_DIR}/src/PCPProtocol.cpp
	${CMAKE_SOURCE_DIR}/src/PCPGateway.cpp ${CMAKE_SOURCE_DIR}/src/NetworkInterfaces.cpp)
target_link_libraries (PCPManagerTest CRYPTOPP::CRYPTOPP ${Boost_LIBRARIES})
if (WIN32)
	target_link_libraries (PCPManagerTest iphlpapi)
endif ()

# Config migration, downgrade compatibility and the shared core sleep policy.
add_muleunit_test (PowerManagementTest)
add_muleunit_test (SearchRatingFilterTest)
add_muleunit_test (SearchCanceledFilterTest)
# One aMule per profile folder.
add_muleunit_test (InstanceLockTest ${CMAKE_SOURCE_DIR}/src/InstanceLock.cpp)
target_link_libraries (InstanceLockTest CRYPTOPP::CRYPTOPP)

# The rare and common source-count thresholds, against the sorted list they were read from before.
add_muleunit_test (SourceCountThresholdsTest)

# Shared application anchors for headless tests that link production core code.
function (add_application_test_stubs target)
	target_sources (${target} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/ApplicationTestStubs.cpp)
	if (ENABLE_UPNP)
		# CamuleApp's destructor needs the complete UPnP mapping type.
		target_include_directories (${target} PRIVATE
			$<TARGET_PROPERTY:UPNP::Shared,INTERFACE_INCLUDE_DIRECTORIES>)
	endif()
endfunction()

find_package (Python3 QUIET COMPONENTS Interpreter)

if (BUILD_FILEVIEW AND Python3_Interpreter_FOUND)
	add_test (NAME FileViewLoggingRegressionTest
		COMMAND ${Python3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/FileViewLoggingRegressionTest.py $<TARGET_FILE:fileview>
	)
endif ()

if (Python3_Interpreter_FOUND)
	add_executable (ConsoleLoggerProbe
		ConsoleLoggerProbe.cpp
		${CMAKE_SOURCE_DIR}/src/LoggerConsole.cpp
	)
	target_include_directories (ConsoleLoggerProbe PRIVATE
		${CMAKE_BINARY_DIR} ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/src/include ${CMAKE_SOURCE_DIR}/src/libs
	)
	target_link_libraries (ConsoleLoggerProbe mulecommon)
	add_test (NAME ConsoleLoggerIdentityTest
		COMMAND ${Python3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/ConsoleLoggerIdentityTest.py $<TARGET_FILE:ConsoleLoggerProbe>
	)
	# 60 s lane. On Windows runners a run of the probe has stalled past 10 s.
	set_tests_properties (ConsoleLoggerIdentityTest PROPERTIES LABELS "slow")
	add_test (NAME IntegrationFixtureUnitTest
		COMMAND ${Python3_EXECUTABLE} -u ${CMAKE_CURRENT_SOURCE_DIR}/IntegrationFixtureUnitTest.py -v
	)
	# 60 s lane. Python startup and temporary-file I/O are slow on Windows runners.
	set_tests_properties (IntegrationFixtureUnitTest PROPERTIES LABELS "slow")
endif ()

set (_boost_test_toolchain_args)
foreach (_variable CMAKE_CXX_COMPILER CMAKE_CXX_COMPILER_ARG1 CMAKE_TOOLCHAIN_FILE
	CMAKE_GENERATOR CMAKE_GENERATOR_PLATFORM CMAKE_GENERATOR_TOOLSET CMAKE_MAKE_PROGRAM)
	if (DEFINED ${_variable} AND NOT "${${_variable}}" STREQUAL "")
		list (APPEND _boost_test_toolchain_args "-DTEST_${_variable}=${${_variable}}")
	endif()
endforeach()
add_test (NAME BoostCMakeConfigTest
	COMMAND ${CMAKE_COMMAND}
		-DAMULE_SOURCE_DIR=${CMAKE_SOURCE_DIR}
		-DTEST_BINARY_DIR=${CMAKE_BINARY_DIR}/boost-cmake-contract
		${_boost_test_toolchain_args}
		-P ${CMAKE_CURRENT_SOURCE_DIR}/BoostCMakeConfigTest.cmake
)
# Configures and builds a small project.
set_tests_properties (BoostCMakeConfigTest PROPERTIES LABELS "slow")
unset (_boost_test_toolchain_args)

add_test (NAME QuicCMakeConfigTest
	COMMAND ${CMAKE_COMMAND}
		-DAMULE_SOURCE_DIR=${CMAKE_SOURCE_DIR}
		-DTEST_BINARY_DIR=${CMAKE_BINARY_DIR}/quic-cmake-contract
		-P ${CMAKE_CURRENT_SOURCE_DIR}/QuicCMakeConfigTest.cmake
)

# Native icon rendering needs wx core and a display (skipped if unavailable).
if (BUILD_MONOLITHIC OR BUILD_REMOTEGUI)
	add_executable (ClipboardLinkUiTest
		ClipboardLinkUiTest.cpp
		${CMAKE_SOURCE_DIR}/src/MuleTextCtrl.cpp
	)
	target_include_directories (ClipboardLinkUiTest PRIVATE ${CMAKE_SOURCE_DIR}/src)
	target_link_libraries (ClipboardLinkUiTest PRIVATE wxWidgets::CORE)
	if (WIN32)
		# Match other native wx tests: Common Controls v6 and DPI manifest.
		target_sources (ClipboardLinkUiTest PRIVATE IconArtworkTest.rc)
		target_include_directories (ClipboardLinkUiTest PRIVATE ${CMAKE_SOURCE_DIR})
	endif ()
	add_test (NAME ClipboardLinkUiTest COMMAND ClipboardLinkUiTest)
	# 60 s lane. The first GUI test can stall on Windows runners.
	set_tests_properties (ClipboardLinkUiTest PROPERTIES SKIP_RETURN_CODE 77 LABELS "gui;slow")

	add_executable (TextClearButtonTest
		TextClearButtonTest.cpp
		${CMAKE_SOURCE_DIR}/src/CamuleArtProvider.cpp
		${CMAKE_SOURCE_DIR}/src/icons/icon_data.c
	)
	target_include_directories (TextClearButtonTest PRIVATE ${CMAKE_SOURCE_DIR}/src)
	target_link_libraries (TextClearButtonTest PRIVATE wxWidgets::CORE)
	if (WIN32)
		target_sources (TextClearButtonTest PRIVATE IconArtworkTest.rc)
		target_include_directories (TextClearButtonTest PRIVATE ${CMAKE_SOURCE_DIR})
	endif ()
	add_test (NAME TextClearButtonTest COMMAND TextClearButtonTest)
	set_tests_properties (TextClearButtonTest PROPERTIES SKIP_RETURN_CODE 77 LABELS "gui")

	add_executable (IconArtworkTest
		IconArtworkTest.cpp
		${CMAKE_SOURCE_DIR}/src/CamuleArtProvider.cpp
		${CMAKE_SOURCE_DIR}/src/CountryFlags.cpp
		${CMAKE_SOURCE_DIR}/src/MenuIcons.cpp
		${CMAKE_SOURCE_DIR}/src/icons/icon_data.c
	)
	target_include_directories (IconArtworkTest PRIVATE ${CMAKE_SOURCE_DIR}/src)
	find_package (Threads REQUIRED)
	target_link_libraries (IconArtworkTest PRIVATE wxWidgets::CORE Threads::Threads)
	if (WIN32)
		# wx core imports Common Controls v6 entry points. Match the GUI's
		# activation context and DPI awareness before the DLL loader runs.
		target_sources (IconArtworkTest PRIVATE IconArtworkTest.rc)
		target_include_directories (IconArtworkTest PRIVATE ${CMAKE_SOURCE_DIR})
		# MiniDumpWriteDump for the hang watchdog.
		target_link_libraries (IconArtworkTest PRIVATE dbghelp)
	endif()
	if (APPLE)
		target_sources (IconArtworkTest PRIVATE ${CMAKE_SOURCE_DIR}/src/MenuIcons_mac.mm)
		target_link_libraries (IconArtworkTest PRIVATE "-framework AppKit")
	endif()
	add_test (NAME IconArtworkTest COMMAND IconArtworkTest)
	set_tests_properties (IconArtworkTest PROPERTIES SKIP_RETURN_CODE 77 LABELS "gui")
	if (UNIX AND NOT APPLE)
		add_test (NAME IconArtworkHeadlessTest
			COMMAND ${CMAKE_COMMAND}
				-DICON_ARTWORK_TEST=$<TARGET_FILE:IconArtworkTest>
				-P ${CMAKE_CURRENT_SOURCE_DIR}/IconArtworkHeadlessTest.cmake
		)
		add_test (NAME IconArtworkDarkTest COMMAND IconArtworkTest)
		add_test (NAME IconArtworkHighContrastTest COMMAND IconArtworkTest)
		set_tests_properties (IconArtworkDarkTest PROPERTIES
			ENVIRONMENT "GTK_THEME=Adwaita:dark" SKIP_RETURN_CODE 77 LABELS "gui")
		set_tests_properties (IconArtworkHighContrastTest PROPERTIES
			ENVIRONMENT "GTK_THEME=HighContrast" SKIP_RETURN_CODE 77 LABELS "gui")
	endif()
endif()

if (APPLE AND (BUILD_MONOLITHIC OR BUILD_REMOTEGUI))
	add_executable (NativeTrayIconMacTest NativeTrayIconMacTest.mm ${CMAKE_SOURCE_DIR}/src/NativeTrayIcon_mac.mm)
	target_include_directories (NativeTrayIconMacTest PRIVATE "${CMAKE_BINARY_DIR}" "${CMAKE_SOURCE_DIR}/src")
	target_link_libraries (NativeTrayIconMacTest PRIVATE wxWidgets::CORE wxWidgets::ADV "-framework AppKit")
	add_test (NAME NativeTrayIconMacTest COMMAND NativeTrayIconMacTest)
	set_tests_properties (NativeTrayIconMacTest PROPERTIES LABELS "gui" TIMEOUT 30 SKIP_RETURN_CODE 77)
endif ()

# The checked-in lexer and native IPv6 rule store, without the application.
add_executable (IPFilterIPv6Test
	IPFilterIPv6Test.cpp
	${CMAKE_SOURCE_DIR}/src/IPFilterScanner.cpp
	${CMAKE_SOURCE_DIR}/src/NetworkAddress.cpp
	${CMAKE_SOURCE_DIR}/src/LoggerConsole.cpp
)
add_test (NAME IPFilterIPv6Test COMMAND IPFilterIPv6Test)
target_include_directories (IPFilterIPv6Test PRIVATE
	${CMAKE_BINARY_DIR}
	${CMAKE_SOURCE_DIR}/src
	${CMAKE_SOURCE_DIR}/src/include
)
target_link_libraries (IPFilterIPv6Test muleunit mulecommon ${Boost_LIBRARIES})

# Live speed displays: one-second startup, step changes, idle expiry, and peer totals.
add_executable (DisplayRateCounterTest DisplayRateCounterTest.cpp)
add_test (NAME DisplayRateCounterTest COMMAND DisplayRateCounterTest)
target_include_directories (DisplayRateCounterTest PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries (DisplayRateCounterTest muleunit mulecommon)
if (LIBATOMIC)
	target_link_libraries (DisplayRateCounterTest ${LIBATOMIC})
endif()

# EC push delivery resumes after the recursion cap without a socket completion.
add_executable (ECNotificationDrainTest ECNotificationDrainTest.cpp)
add_test (NAME ECNotificationDrainTest COMMAND ECNotificationDrainTest)
target_include_directories (ECNotificationDrainTest PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries (ECNotificationDrainTest muleunit mulecommon)

# Source and notes publication traversal without a running Kad instance.
add_executable (KadPublishCursorTest KadPublishCursorTest.cpp)
add_test (NAME KadPublishCursorTest COMMAND KadPublishCursorTest)
target_include_directories (KadPublishCursorTest PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries (KadPublishCursorTest muleunit mulecommon)

# Callback and buddy eligibility without a running Kad instance.
add_executable (KadCallbackPolicyTest KadCallbackPolicyTest.cpp)
add_test (NAME KadCallbackPolicyTest COMMAND KadCallbackPolicyTest)
target_include_directories (KadCallbackPolicyTest PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries (KadCallbackPolicyTest muleunit mulecommon)

# Validate and serialize the production buddy callback relay without live sockets.
add_executable (KadBuddyCallbackTest
	KadBuddyCallbackTest.cpp
	${CMAKE_SOURCE_DIR}/src/Tag.cpp
	${CMAKE_SOURCE_DIR}/src/SafeFile.cpp
	${CMAKE_SOURCE_DIR}/src/MemFile.cpp
	${CMAKE_SOURCE_DIR}/src/kademlia/utils/UInt128.cpp
	${CMAKE_SOURCE_DIR}/src/LoggerConsole.cpp
)
add_test (NAME KadBuddyCallbackTest COMMAND KadBuddyCallbackTest)
target_include_directories (KadBuddyCallbackTest PRIVATE
	${CMAKE_BINARY_DIR} ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/src/include
)
target_link_libraries (KadBuddyCallbackTest muleunit mulecommon)

# The crypt fields of a Kad buddy callback: codecs, the target's choice and state.
add_executable (KadCallbackCryptTest KadCallbackCryptTest.cpp)
add_test (NAME KadCallbackCryptTest COMMAND KadCallbackCryptTest)
target_include_directories (KadCallbackCryptTest PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_compile_features (KadCallbackCryptTest PRIVATE cxx_std_17)
target_link_libraries (KadCallbackCryptTest muleunit mulecommon)

# Byte-order conversion between aMule's and eMule's TAG_BUDDYHASH layouts (#1835).
add_executable (KadBuddyIdLayoutTest KadBuddyIdLayoutTest.cpp)
add_test (NAME KadBuddyIdLayoutTest COMMAND KadBuddyIdLayoutTest)
target_include_directories (KadBuddyIdLayoutTest PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries (KadBuddyIdLayoutTest muleunit mulecommon)

# Buddy keepalives and receive expiry with a deterministic monotonic clock.
add_executable (KadBuddyLivenessTest KadBuddyLivenessTest.cpp)
add_test (NAME KadBuddyLivenessTest COMMAND KadBuddyLivenessTest)
target_include_directories (KadBuddyLivenessTest PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries (KadBuddyLivenessTest muleunit mulecommon)

# Failed buddy IP cooldown with a deterministic clock.
add_executable (KadBuddyRetryTest KadBuddyRetryTest.cpp)
add_test (NAME KadBuddyRetryTest COMMAND KadBuddyRetryTest)
target_include_directories (KadBuddyRetryTest PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries (KadBuddyRetryTest muleunit mulecommon)

# Buddy counter peaks and the relay log summary.
add_muleunit_test (KadBuddyStatsTest)

# How many buddies a node serves, the NAT-T slots and who is admitted.
add_muleunit_test (KadServedBuddyPolicyTest)

# When a firewalled node searches for a buddy and which target it looks up.
add_muleunit_test (KadBuddySearchPolicyTest ${CMAKE_SOURCE_DIR}/src/kademlia/utils/UInt128.cpp)

# The Kad firewall state across an hourly recheck, with the clock passed in.
add_executable (KadFirewallRecheckTest KadFirewallRecheckTest.cpp)
add_test (NAME KadFirewallRecheckTest COMMAND KadFirewallRecheckTest)
target_include_directories (KadFirewallRecheckTest PRIVATE
	${CMAKE_SOURCE_DIR}/src
	${CMAKE_SOURCE_DIR}/src/include
)
target_link_libraries (KadFirewallRecheckTest muleunit mulecommon)

# When to ask the server for another test of our TCP port, with the clock passed in.
add_muleunit_test (ServerPortRecheckTest)

# Firewall-check replies: each peer we asked answers each kind once.
add_executable (KadFirewallCheckRequestsTest KadFirewallCheckRequestsTest.cpp)
add_test (NAME KadFirewallCheckRequestsTest COMMAND KadFirewallCheckRequestsTest)
target_include_directories (KadFirewallCheckRequestsTest PRIVATE
	${CMAKE_SOURCE_DIR}/src
	${CMAKE_SOURCE_DIR}/src/include
)
target_link_libraries (KadFirewallCheckRequestsTest muleunit mulecommon)

# Which connections a Kad TCP firewall check may acknowledge over.
add_executable (KadFirewallCheckPolicyTest KadFirewallCheckPolicyTest.cpp)
add_test (NAME KadFirewallCheckPolicyTest COMMAND KadFirewallCheckPolicyTest)
target_include_directories (KadFirewallCheckPolicyTest PRIVATE
	${CMAKE_SOURCE_DIR}/src
	${CMAKE_SOURCE_DIR}/src/include
)
target_link_libraries (KadFirewallCheckPolicyTest muleunit mulecommon)

# Our Kad public IP: a change needs reports from two /24s.
add_executable (KadPublicIPVoteTest KadPublicIPVoteTest.cpp)
add_test (NAME KadPublicIPVoteTest COMMAND KadPublicIPVoteTest)
target_include_directories (KadPublicIPVoteTest PRIVATE
	${CMAKE_SOURCE_DIR}/src
	${CMAKE_SOURCE_DIR}/src/include
)
target_link_libraries (KadPublicIPVoteTest muleunit mulecommon)

# Our outside Kad UDP port: measured by two equal answers, then checked by each answer.
add_executable (KadExternPortTest KadExternPortTest.cpp)
add_test (NAME KadExternPortTest COMMAND KadExternPortTest)
target_include_directories (KadExternPortTest PRIVATE
	${CMAKE_SOURCE_DIR}/src
	${CMAKE_SOURCE_DIR}/src/include
)
target_link_libraries (KadExternPortTest muleunit mulecommon)

# Production UDP verification queries with a deterministic clock.
add_executable (KadUDPFirewallIntegrationTest
	KadUDPFirewallIntegrationTest.cpp
	${CMAKE_SOURCE_DIR}/src/kademlia/kademlia/UDPFirewallTester.cpp
	${CMAKE_SOURCE_DIR}/src/kademlia/routing/Contact.cpp
	${CMAKE_SOURCE_DIR}/src/kademlia/utils/UInt128.cpp
	${CMAKE_SOURCE_DIR}/src/LoggerConsole.cpp
)
target_compile_definitions (KadUDPFirewallIntegrationTest PRIVATE AMULE_DAEMON)
target_include_directories (KadUDPFirewallIntegrationTest PRIVATE
	${CMAKE_BINARY_DIR} ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/src/include
	${CMAKE_SOURCE_DIR}/src/libs ${CMAKE_BINARY_DIR}/src/libs
	${CMAKE_BINARY_DIR}/src/libs/ec/cpp
)
add_application_test_stubs (KadUDPFirewallIntegrationTest)
target_link_libraries (KadUDPFirewallIntegrationTest muleunit mulecommon wxWidgets::BASE CRYPTOPP::CRYPTOPP)
add_test (NAME KadUDPFirewallIntegrationTest COMMAND KadUDPFirewallIntegrationTest)

# Tagged protocol identity is pure value semantics and does not require live clients.
add_executable (ProtocolPeerIdentityTest ProtocolPeerIdentityTest.cpp)
add_test (NAME ProtocolPeerIdentityTest COMMAND ProtocolPeerIdentityTest)
target_include_directories (ProtocolPeerIdentityTest PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries (ProtocolPeerIdentityTest muleunit mulecommon)

# Worker admission and mount lookup run without the application or real disks.
add_executable (StorageReadPoolTest StorageReadPoolTest.cpp)
add_test (NAME StorageReadPoolTest COMMAND StorageReadPoolTest)
target_include_directories (StorageReadPoolTest PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries (StorageReadPoolTest muleunit mulecommon)

add_executable (UploadStorageMapTest UploadStorageMapTest.cpp)
add_test (NAME UploadStorageMapTest COMMAND UploadStorageMapTest)
target_include_directories (UploadStorageMapTest PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries (UploadStorageMapTest muleunit mulecommon)

# Per-socket refill thresholds use original payload, independent of statistics resets.
add_executable (UploadRefillTest UploadRefillTest.cpp)
add_test (NAME UploadRefillTest COMMAND UploadRefillTest)
target_include_directories (UploadRefillTest PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries (UploadRefillTest muleunit mulecommon)

add_executable (RequestPacingTest RequestPacingTest.cpp)
add_test (NAME RequestPacingTest COMMAND RequestPacingTest)
target_include_directories (RequestPacingTest PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/src/include)
target_link_libraries (RequestPacingTest muleunit mulecommon)

# The done-list cap, without live clients.
add_executable (UploadBlockListsTest UploadBlockListsTest.cpp)
add_test (NAME UploadBlockListsTest COMMAND UploadBlockListsTest)
target_include_directories (UploadBlockListsTest PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/src/libs)
target_link_libraries (UploadBlockListsTest muleunit mulecommon)

add_executable (DeadSourceKeyTest DeadSourceKeyTest.cpp)
add_test (NAME DeadSourceKeyTest COMMAND DeadSourceKeyTest)
target_include_directories (DeadSourceKeyTest PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries (DeadSourceKeyTest muleunit mulecommon)

add_executable (ChatStateTest ChatStateTest.cpp)
add_test (NAME ChatStateTest COMMAND ChatStateTest)
target_include_directories (ChatStateTest PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries (ChatStateTest muleunit mulecommon)

# When our Kad buddy pointer goes out, its key, and which storers get it (#2513).
add_executable (KadPointerPolicyTest KadPointerPolicyTest.cpp)
add_test (NAME KadPointerPolicyTest COMMAND KadPointerPolicyTest)
target_include_directories (KadPointerPolicyTest PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries (KadPointerPolicyTest muleunit mulecommon)

add_executable (KadPointerCacheTest KadPointerCacheTest.cpp)
add_test (NAME KadPointerCacheTest COMMAND KadPointerCacheTest)
target_include_directories (KadPointerCacheTest PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries (KadPointerCacheTest muleunit mulecommon)

# The tags of our type 3/5 records and of our buddy pointer record (#2513).
add_executable (KadSourceRecordTagsTest
	KadSourceRecordTagsTest.cpp
	${CMAKE_SOURCE_DIR}/src/KadSourceRecordTags.cpp
	${CMAKE_SOURCE_DIR}/src/Tag.cpp
	${CMAKE_SOURCE_DIR}/src/SafeFile.cpp
	${CMAKE_SOURCE_DIR}/src/MemFile.cpp
)
add_test (NAME KadSourceRecordTagsTest COMMAND KadSourceRecordTagsTest)
target_include_directories (KadSourceRecordTagsTest PRIVATE
	${CMAKE_BINARY_DIR} ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/src/include
)
target_link_libraries (KadSourceRecordTagsTest muleunit mulecommon)

add_executable (KadPublishPolicyTest KadPublishPolicyTest.cpp)
add_test (NAME KadPublishPolicyTest COMMAND KadPublishPolicyTest)
target_include_directories (KadPublishPolicyTest PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries (KadPublishPolicyTest muleunit mulecommon)

# Deterministic source retry eligibility and dead-source expiry policy.
add_executable (SourceRetryPolicyTest SourceRetryPolicyTest.cpp)
target_include_directories (SourceRetryPolicyTest PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/src/include)
target_link_libraries (SourceRetryPolicyTest muleunit mulecommon)
add_test (NAME SourceRetryPolicyTest COMMAND SourceRetryPolicyTest)

# EC writes reach these setters directly, so they must clamp to the shared limits.
add_executable (SourceSearchLimitsTest SourceSearchLimitsTest.cpp)
add_test (NAME SourceSearchLimitsTest COMMAND SourceSearchLimitsTest)
target_include_directories (SourceSearchLimitsTest PRIVATE ${CMAKE_BINARY_DIR} ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/src/include)
target_link_libraries (SourceSearchLimitsTest muleunit mulecommon)

add_executable (IPv6PinholePolicyTest IPv6PinholePolicyTest.cpp)
add_test (NAME IPv6PinholePolicyTest COMMAND IPv6PinholePolicyTest)
target_include_directories (IPv6PinholePolicyTest PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries (IPv6PinholePolicyTest muleunit mulecommon)

add_executable (AdvertisedIPv6Test AdvertisedIPv6Test.cpp ${CMAKE_SOURCE_DIR}/src/DataToText.cpp)
add_test (NAME AdvertisedIPv6Test COMMAND AdvertisedIPv6Test)
target_include_directories (AdvertisedIPv6Test PRIVATE
	${CMAKE_BINARY_DIR}
	${CMAKE_SOURCE_DIR}/src
	${CMAKE_SOURCE_DIR}/src/include
	${CMAKE_SOURCE_DIR}/src/libs
)
target_link_libraries (AdvertisedIPv6Test muleunit mulecommon)

add_muleunit_test (IPv6ReachabilityProofTest)

add_muleunit_test (ServerIPv6VerdictTest)


# Credit identity and wait ownership run without the application. The test supplies
# a deterministic GetTickCount64; do not link the production clock into this target.
add_executable (ClientCreditsTest
	ClientCreditsTest.cpp
	${CMAKE_SOURCE_DIR}/src/ClientCredits.cpp
	${CMAKE_SOURCE_DIR}/src/LoggerConsole.cpp
)
add_test (NAME ClientCreditsTest COMMAND ClientCreditsTest)
target_include_directories (ClientCreditsTest PRIVATE
	${CMAKE_BINARY_DIR}
	${CMAKE_SOURCE_DIR}/src
	${CMAKE_SOURCE_DIR}/src/include
)
target_link_libraries (ClientCreditsTest muleunit mulecommon)

# The clients.met metadata trailer, on a CMemFile.
add_executable (ClientMetaTrailerTest
	ClientMetaTrailerTest.cpp
	${CMAKE_SOURCE_DIR}/src/ClientMetaTrailer.cpp
	${CMAKE_SOURCE_DIR}/src/SafeFile.cpp
	${CMAKE_SOURCE_DIR}/src/CFile.cpp
	${CMAKE_SOURCE_DIR}/src/MemFile.cpp
	${CMAKE_SOURCE_DIR}/src/kademlia/utils/UInt128.cpp
	${CMAKE_SOURCE_DIR}/src/Tag.cpp
	${CMAKE_SOURCE_DIR}/src/LoggerConsole.cpp
	${CMAKE_SOURCE_DIR}/src/libs/common/Path.cpp
)
add_test (NAME ClientMetaTrailerTest COMMAND ClientMetaTrailerTest)
target_include_directories (ClientMetaTrailerTest PRIVATE
	${CMAKE_BINARY_DIR}
	${CMAKE_SOURCE_DIR}/src
	${CMAKE_SOURCE_DIR}/src/include
)
target_link_libraries (ClientMetaTrailerTest muleunit mulecommon)

# Tracked endpoint history is independent of live clients and the application clock.
add_executable (TrackedClientRecordTest TrackedClientRecordTest.cpp)
add_test (NAME TrackedClientRecordTest COMMAND TrackedClientRecordTest)
target_include_directories (TrackedClientRecordTest PRIVATE
	${CMAKE_BINARY_DIR}
	${CMAKE_SOURCE_DIR}/src
	${CMAKE_SOURCE_DIR}/src/include
)
target_link_libraries (TrackedClientRecordTest muleunit mulecommon)

# SecIdent negotiation is pure policy. The packet handlers and RSA entry points
# depend on theApp, sockets and the live credit store; this target needs none of
# them and exercises the no-IPv4 prerequisite before native IPv6 peers exist.
add_executable (SecIdentTest SecIdentTest.cpp)
add_test (NAME SecIdentTest COMMAND SecIdentTest)
target_include_directories (SecIdentTest
	PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/src/include
)
target_link_libraries (SecIdentTest muleunit mulecommon)

# Pure bounded EAQC request ledger, keyed by the confirmed wire fields.
add_executable (QuicCapsRequestLedgerTest QuicCapsRequestLedgerTest.cpp ${CMAKE_SOURCE_DIR}/src/NetworkAddress.cpp)
add_test (NAME QuicCapsRequestLedgerTest COMMAND QuicCapsRequestLedgerTest)
target_include_directories (QuicCapsRequestLedgerTest PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/src/include)
target_link_libraries (QuicCapsRequestLedgerTest muleunit mulecommon ${Boost_LIBRARIES})

# Pure QUIC capability state, keyed by authenticated peer identity.
add_executable (QuicCapabilityCacheTest QuicCapabilityCacheTest.cpp ${CMAKE_SOURCE_DIR}/src/NetworkAddress.cpp)
add_test (NAME QuicCapabilityCacheTest COMMAND QuicCapabilityCacheTest)
target_include_directories (QuicCapabilityCacheTest PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/src/include)
target_link_libraries (QuicCapabilityCacheTest muleunit mulecommon ${Boost_LIBRARIES})

# Pure QUIC NAT-T wire identity and peer proof helpers.
add_executable (QuicNattProtocolTest QuicNattProtocolTest.cpp)
add_test (NAME QuicNattProtocolTest COMMAND QuicNattProtocolTest)
target_include_directories (QuicNattProtocolTest PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries (QuicNattProtocolTest muleunit mulecommon)

# CAPS holdoff policy, and its tick loop driven through fakes.
add_executable (QuicCapsHoldoffTest QuicCapsHoldoffTest.cpp)
add_test (NAME QuicCapsHoldoffTest COMMAND QuicCapsHoldoffTest)
target_include_directories (QuicCapsHoldoffTest PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries (QuicCapsHoldoffTest muleunit mulecommon)

# Direct outbound eligibility, without the application or libutp.
add_executable (UtpDialPolicyTest UtpDialPolicyTest.cpp)
target_include_directories (UtpDialPolicyTest PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/src/include)
target_link_libraries (UtpDialPolicyTest muleunit mulecommon)
add_test (NAME UtpDialPolicyTest COMMAND UtpDialPolicyTest)

add_executable (UploadCallbackPolicyTest UploadCallbackPolicyTest.cpp)
target_include_directories (UploadCallbackPolicyTest PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries (UploadCallbackPolicyTest muleunit mulecommon)
add_test (NAME UploadCallbackPolicyTest COMMAND UploadCallbackPolicyTest)

add_executable (UploadQueueKeepAlivePolicyTest UploadQueueKeepAlivePolicyTest.cpp)
target_include_directories (UploadQueueKeepAlivePolicyTest PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries (UploadQueueKeepAlivePolicyTest muleunit mulecommon)
add_test (NAME UploadQueueKeepAlivePolicyTest COMMAND UploadQueueKeepAlivePolicyTest)

add_executable (ServerCallbackRequestsTest ServerCallbackRequestsTest.cpp)
target_include_directories (ServerCallbackRequestsTest PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries (ServerCallbackRequestsTest muleunit mulecommon)
add_test (NAME ServerCallbackRequestsTest COMMAND ServerCallbackRequestsTest)

add_executable (ServerIPv6CallbackTest ServerIPv6CallbackTest.cpp)
target_include_directories (ServerIPv6CallbackTest PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries (ServerIPv6CallbackTest muleunit mulecommon)
add_test (NAME ServerIPv6CallbackTest COMMAND ServerIPv6CallbackTest)

# Pure admission and rate-limit policy for the future NAT rendezvous control path.
add_executable (NatRendezvousPolicyTest
	NatRendezvousPolicyTest.cpp
	${CMAKE_SOURCE_DIR}/src/NetworkAddress.cpp
)
add_test (NAME NatRendezvousPolicyTest COMMAND NatRendezvousPolicyTest)
target_compile_definitions (NatRendezvousPolicyTest PRIVATE ENABLE_NAT_TRAVERSAL)
target_include_directories (NatRendezvousPolicyTest PRIVATE
	${CMAKE_BINARY_DIR}
	${CMAKE_SOURCE_DIR}/src
	${CMAKE_SOURCE_DIR}/src/include
)
target_link_libraries (NatRendezvousPolicyTest muleunit ${Boost_LIBRARIES})

# The served side of the direct NAT-T path to a Kad type 6 source: the 0x95 decision and the CAPS rule.
add_executable (DirectNatTPolicyTest DirectNatTPolicyTest.cpp)
add_test (NAME DirectNatTPolicyTest COMMAND DirectNatTPolicyTest)
target_include_directories (DirectNatTPolicyTest PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries (DirectNatTPolicyTest muleunit mulecommon)

# Which transport a NAT-T rendezvous dial tries next.
add_executable (NatTTransportPolicyTest NatTTransportPolicyTest.cpp)
add_test (NAME NatTTransportPolicyTest COMMAND NatTTransportPolicyTest)
target_include_directories (NatTTransportPolicyTest PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries (NatTTransportPolicyTest muleunit mulecommon)

add_executable (NatKeyFrameTest NatKeyFrameTest.cpp ${CMAKE_SOURCE_DIR}/src/NetworkAddress.cpp)
target_include_directories (NatKeyFrameTest PRIVATE
	${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/src/include ${CMAKE_BINARY_DIR}
)
target_compile_features (NatKeyFrameTest PRIVATE cxx_std_17)
target_link_libraries (NatKeyFrameTest muleunit mulecommon ${Boost_LIBRARIES})
add_test (NAME NatKeyFrameTest COMMAND NatKeyFrameTest)

add_muleunit_test (NatSourceEchoTest)

# UdpObfuscationPolicy.h includes PeerAddressing.h, so this target links NetworkAddress.cpp as
# PeerAddressingTest does.
add_executable (UdpObfuscationPolicyTest
	UdpObfuscationPolicyTest.cpp
	${CMAKE_SOURCE_DIR}/src/NetworkAddress.cpp
)
target_include_directories (UdpObfuscationPolicyTest
	PRIVATE ${CMAKE_SOURCE_DIR}/src
	PRIVATE ${CMAKE_BINARY_DIR}
	PRIVATE ${CMAKE_SOURCE_DIR}/src/include
)
target_compile_features (UdpObfuscationPolicyTest PRIVATE cxx_std_17)
target_link_libraries (UdpObfuscationPolicyTest muleunit mulecommon ${Boost_LIBRARIES})
add_test (NAME UdpObfuscationPolicyTest COMMAND UdpObfuscationPolicyTest)

add_executable (UdpThrottleChargeTest UdpThrottleChargeTest.cpp)
target_include_directories (UdpThrottleChargeTest PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_BINARY_DIR})
target_compile_features (UdpThrottleChargeTest PRIVATE cxx_std_17)
target_link_libraries (UdpThrottleChargeTest muleunit mulecommon)
add_test (NAME UdpThrottleChargeTest COMMAND UdpThrottleChargeTest)

add_executable (EncryptionRequirementTest EncryptionRequirementTest.cpp)
target_include_directories (EncryptionRequirementTest PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_BINARY_DIR})
target_compile_features (EncryptionRequirementTest PRIVATE cxx_std_17)
target_link_libraries (EncryptionRequirementTest muleunit mulecommon)
add_test (NAME EncryptionRequirementTest COMMAND EncryptionRequirementTest)

# Pure experimental wire codecs, exercised even when application support is OFF.
add_executable (NatServerHolePunchTest NatServerHolePunchTest.cpp ${CMAKE_SOURCE_DIR}/src/NetworkAddress.cpp)
target_include_directories (NatServerHolePunchTest PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/src/include ${CMAKE_BINARY_DIR})
target_compile_features (NatServerHolePunchTest PRIVATE cxx_std_17)
target_compile_definitions (NatServerHolePunchTest PRIVATE ENABLE_NAT_TRAVERSAL)
target_link_libraries (NatServerHolePunchTest muleunit mulecommon ${Boost_LIBRARIES})
add_test (NAME NatServerHolePunchTest COMMAND NatServerHolePunchTest)

# The server's ST_IPV6 and ST_NATT_IPV6 decoding, pure. CNetworkAddress needs its .cpp linked.
add_executable (ServerNatTIPv6Test ServerNatTIPv6Test.cpp ${CMAKE_SOURCE_DIR}/src/NetworkAddress.cpp)
target_include_directories (ServerNatTIPv6Test PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/src/include ${CMAKE_BINARY_DIR})
target_compile_features (ServerNatTIPv6Test PRIVATE cxx_std_17)
target_link_libraries (ServerNatTIPv6Test muleunit mulecommon ${Boost_LIBRARIES})
add_test (NAME ServerNatTIPv6Test COMMAND ServerNatTIPv6Test)

# The IPv6 0x9F decision, pure.
add_executable (NatServerIPv6KeepaliveTest NatServerIPv6KeepaliveTest.cpp ${CMAKE_SOURCE_DIR}/src/NetworkAddress.cpp)
target_include_directories (NatServerIPv6KeepaliveTest PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/src/include ${CMAKE_BINARY_DIR})
target_compile_features (NatServerIPv6KeepaliveTest PRIVATE cxx_std_17)
target_compile_definitions (NatServerIPv6KeepaliveTest PRIVATE ENABLE_NAT_TRAVERSAL)
target_link_libraries (NatServerIPv6KeepaliveTest muleunit mulecommon ${Boost_LIBRARIES})
add_test (NAME NatServerIPv6KeepaliveTest COMMAND NatServerIPv6KeepaliveTest)

add_executable (NatServerKeepaliveProofTest
	NatServerKeepaliveProofTest.cpp
	${CMAKE_SOURCE_DIR}/src/NatServerKeepaliveProof.cpp
)
target_include_directories (NatServerKeepaliveProofTest PRIVATE
	${CMAKE_BINARY_DIR} ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/src/include)
target_compile_features (NatServerKeepaliveProofTest PRIVATE cxx_std_17)
target_compile_definitions (NatServerKeepaliveProofTest PRIVATE ENABLE_NAT_TRAVERSAL)
target_link_libraries (NatServerKeepaliveProofTest muleunit mulecommon CRYPTOPP::CRYPTOPP)
add_test (NAME NatServerKeepaliveProofTest COMMAND NatServerKeepaliveProofTest)

# Local control framing and pure relay decisions; no sockets or libutp.
add_executable (NatRendezvousProtocolTest
	NatRendezvousProtocolTest.cpp
	${CMAKE_SOURCE_DIR}/src/NetworkAddress.cpp
)
add_test (NAME NatRendezvousProtocolTest COMMAND NatRendezvousProtocolTest)
target_include_directories (NatRendezvousProtocolTest PRIVATE
	${CMAKE_BINARY_DIR}
	${CMAKE_SOURCE_DIR}/src
	${CMAKE_SOURCE_DIR}/src/include
)
target_link_libraries (NatRendezvousProtocolTest muleunit ${Boost_LIBRARIES})

# NAT callback codecs and the OP_IDCHANGE fields, without the application.
add_executable (NatCallbackTest NatCallbackTest.cpp)
target_include_directories (NatCallbackTest PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/src/include ${CMAKE_BINARY_DIR})
target_compile_features (NatCallbackTest PRIVATE cxx_std_17)
target_compile_definitions (NatCallbackTest PRIVATE ENABLE_NAT_TRAVERSAL)
target_link_libraries (NatCallbackTest muleunit mulecommon)
add_test (NAME NatCallbackTest COMMAND NatCallbackTest)

# When a missing server UDP key brings that server's status ping forward.
add_executable (ServerKeyRecoveryTest ServerKeyRecoveryTest.cpp)
target_include_directories (ServerKeyRecoveryTest PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/src/include)
target_link_libraries (ServerKeyRecoveryTest muleunit)
add_test (NAME ServerKeyRecoveryTest COMMAND ServerKeyRecoveryTest)

# The buffering between libutp and the eD2k stack: the would-block contract
# CEMSocket depends on, and the close that must happen exactly once. Header-only
# and free of libutp, so it is compiled and run in every build rather than only
# where ENABLE_UTP is on -- the contract is the same either way.
add_executable (UtpStreamTest
	UtpStreamTest.cpp
)

add_test (NAME UtpStreamTest
	COMMAND UtpStreamTest
)

target_include_directories (UtpStreamTest
	PRIVATE ${CMAKE_BINARY_DIR}
	PRIVATE ${CMAKE_SOURCE_DIR}/src
	PRIVATE ${CMAKE_SOURCE_DIR}/src/include
)

target_link_libraries (UtpStreamTest
	muleunit
)

if (ENABLE_QUIC)
	add_executable (QuicContextTest
		QuicContextTest.cpp
		${CMAKE_SOURCE_DIR}/src/QuicContext.cpp
		${CMAKE_SOURCE_DIR}/src/NetworkAddress.cpp
	)
	add_test (NAME QuicContextTest COMMAND QuicContextTest)
	target_include_directories (QuicContextTest PRIVATE
		${CMAKE_BINARY_DIR}
		${CMAKE_SOURCE_DIR}/src
		${CMAKE_SOURCE_DIR}/src/include
	)
	target_link_libraries (QuicContextTest muleunit ${Boost_LIBRARIES})

	add_executable (QuicNgtcp2AdapterTest
		QuicNgtcp2AdapterTest.cpp
		QuicClientRefTestShim.cpp
		${CMAKE_SOURCE_DIR}/src/QuicNgtcp2Adapter.cpp
		${CMAKE_SOURCE_DIR}/src/QuicContext.cpp
		${CMAKE_SOURCE_DIR}/src/QuicGnuTlsSession.cpp
		${CMAKE_SOURCE_DIR}/src/QuicSocketTransport.cpp
		${CMAKE_SOURCE_DIR}/src/NetworkAddress.cpp
		${CMAKE_SOURCE_DIR}/src/GetTickCount.cpp
	)
	add_test (NAME QuicNgtcp2AdapterTest COMMAND QuicNgtcp2AdapterTest)
	target_include_directories (QuicNgtcp2AdapterTest PRIVATE
		${CMAKE_BINARY_DIR}
		${CMAKE_SOURCE_DIR}/src
		${CMAKE_SOURCE_DIR}/src/include
	)
	target_link_libraries (QuicNgtcp2AdapterTest muleunit Quic::Ngtcp2 ${Boost_LIBRARIES})

	add_executable (QuicNgtcp2HandshakeTest
		QuicNgtcp2HandshakeTest.cpp
		QuicClientRefTestShim.cpp
		${CMAKE_SOURCE_DIR}/src/QuicNgtcp2Adapter.cpp
		${CMAKE_SOURCE_DIR}/src/QuicContext.cpp
		${CMAKE_SOURCE_DIR}/src/QuicGnuTlsSession.cpp
		${CMAKE_SOURCE_DIR}/src/QuicSocketTransport.cpp
		${CMAKE_SOURCE_DIR}/src/NetworkAddress.cpp
		${CMAKE_SOURCE_DIR}/src/GetTickCount.cpp
	)
	add_test (NAME QuicNgtcp2HandshakeTest COMMAND QuicNgtcp2HandshakeTest)
	target_include_directories (QuicNgtcp2HandshakeTest PRIVATE
		${CMAKE_BINARY_DIR}
		${CMAKE_SOURCE_DIR}/src
		${CMAKE_SOURCE_DIR}/src/include
	)
	target_link_libraries (QuicNgtcp2HandshakeTest muleunit Quic::Ngtcp2 ${Boost_LIBRARIES})

	add_executable (QuicGnuTlsSessionTest
		QuicGnuTlsSessionTest.cpp
		${CMAKE_SOURCE_DIR}/src/QuicGnuTlsSession.cpp
	)
	add_test (NAME QuicGnuTlsSessionTest COMMAND QuicGnuTlsSessionTest)
	target_include_directories (QuicGnuTlsSessionTest PRIVATE ${CMAKE_SOURCE_DIR}/src)
	target_link_libraries (QuicGnuTlsSessionTest muleunit Quic::Ngtcp2)
endif()

add_executable (QuicSocketTransportTest
	QuicSocketTransportTest.cpp
	${CMAKE_SOURCE_DIR}/src/QuicSocketTransport.cpp
	${CMAKE_SOURCE_DIR}/src/NetworkAddress.cpp
	${CMAKE_SOURCE_DIR}/src/GetTickCount.cpp
)
add_test (NAME QuicSocketTransportTest COMMAND QuicSocketTransportTest)
target_include_directories (QuicSocketTransportTest PRIVATE ${CMAKE_BINARY_DIR} ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/src/include)
target_link_libraries (QuicSocketTransportTest muleunit mulecommon ${Boost_LIBRARIES})

# The one inbound-stream admission decision for TCP, uTP and QUIC. It needs no transport, so it runs in
# every build.
add_muleunit_test (StreamAdmissionTest)

# One libutp socket behind IStreamTransport: the partial write whose refused
# tail must stay queued, and the close that must happen exactly once. The
# library is a seam here, so this runs in every build like UtpStreamTest.
add_executable (UtpSocketTransportTest
	UtpSocketTransportTest.cpp
	${CMAKE_SOURCE_DIR}/src/NetworkAddress.cpp
)

add_test (NAME UtpSocketTransportTest
	COMMAND UtpSocketTransportTest
)

target_include_directories (UtpSocketTransportTest
	PRIVATE ${CMAKE_BINARY_DIR}
	PRIVATE ${CMAKE_SOURCE_DIR}/src
	PRIVATE ${CMAKE_SOURCE_DIR}/src/include
)

target_link_libraries (UtpSocketTransportTest
	muleunit
	${Boost_LIBRARIES}
)

# Its concurrency case passes with the locks removed unless a race detector watches it. Only this
# target is instrumented: a global -fsanitize=thread breaks the crypto++ version probe.
option (ENABLE_TSAN_TESTS "Also build UtpSocketTransportTest under ThreadSanitizer (Clang or GCC)" OFF)
if (ENABLE_TSAN_TESTS)
	if (WIN32 OR NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
		message (FATAL_ERROR "ENABLE_TSAN_TESTS=YES needs Clang or GCC on a platform with "
			"ThreadSanitizer, and Windows has none. Set ENABLE_TSAN_TESTS=NO.")
	endif()
	add_executable (UtpSocketTransportTsanTest
		UtpSocketTransportTest.cpp
		${CMAKE_SOURCE_DIR}/src/NetworkAddress.cpp
	)
	target_include_directories (UtpSocketTransportTsanTest
		PRIVATE ${CMAKE_BINARY_DIR}
		PRIVATE ${CMAKE_SOURCE_DIR}/src
		PRIVATE ${CMAKE_SOURCE_DIR}/src/include
	)
	target_compile_options (UtpSocketTransportTsanTest PRIVATE -fsanitize=thread -g -O1)
	target_link_options (UtpSocketTransportTsanTest PRIVATE -fsanitize=thread)
	target_link_libraries (UtpSocketTransportTsanTest
		muleunit
		${Boost_LIBRARIES}
	)
	add_test (NAME UtpSocketTransportTsanTest COMMAND UtpSocketTransportTsanTest)
	# A report fails the run even where the test's own checks pass.
	set_tests_properties (UtpSocketTransportTsanTest PROPERTIES
		ENVIRONMENT "TSAN_OPTIONS=halt_on_error=1:exitcode=66")
endif()

add_executable (LibSocketTransportTest
	LibSocketTransportTest.cpp
	# The test includes LibSocket.cpp so it can drain the process-global io_context pool
	# after joining CAsioService, including completions that intentionally queue no event.
	# Same reason NetworkFunctionsTest compiles it: LibSocket.cpp includes
	# LibSocketAsio.cpp, whose Windows interface-resolution path calls
	# DetectNetworkInterfaces(), and this target does not link mulesocket.
	${CMAKE_SOURCE_DIR}/src/NetworkInterfaces.cpp
	${CMAKE_SOURCE_DIR}/src/NetworkAddress.cpp
)

add_test (NAME LibSocketTransportTest
	COMMAND LibSocketTransportTest
)
# 60 s lane. On Windows runners it takes 8 to 9 s of the 10 s budget.
set_tests_properties (LibSocketTransportTest PROPERTIES LABELS "slow")

target_include_directories (LibSocketTransportTest
	PRIVATE ${CMAKE_BINARY_DIR}
	PRIVATE ${CMAKE_SOURCE_DIR}/src
	PRIVATE ${CMAKE_SOURCE_DIR}/src/include
)

target_link_libraries (LibSocketTransportTest
	muleunit
	${Boost_LIBRARIES}
)

if (WIN32)
	# Compiles NetworkInterfaces.cpp rather than linking the library that holds
	# it, so it needs iphlpapi for GetAdaptersAddresses() itself.
	target_link_libraries (LibSocketTransportTest iphlpapi)
endif()

add_executable (PacketTest
	PacketTest.cpp
	ExtSourceExchangeTest.cpp
	SourceExchangePacketTest.cpp
	ServerUDPPacketQueueTest.cpp
	${CMAKE_SOURCE_DIR}/src/Packet.cpp
	${CMAKE_SOURCE_DIR}/src/MemFile.cpp
	${CMAKE_SOURCE_DIR}/src/NetworkAddress.cpp
	${CMAKE_SOURCE_DIR}/src/SafeFile.cpp
	${CMAKE_SOURCE_DIR}/src/Tag.cpp
	${CMAKE_SOURCE_DIR}/src/kademlia/utils/UInt128.cpp
)
target_include_directories (PacketTest PRIVATE
	${CMAKE_BINARY_DIR}
	${CMAKE_SOURCE_DIR}/src
	${CMAKE_SOURCE_DIR}/src/include
)
target_link_libraries (PacketTest muleunit ZLIB::ZLIB ${Boost_LIBRARIES})
add_test (NAME PacketTest COMMAND PacketTest)

add_executable (UploadPacketBuilderTest
	UploadPacketBuilderTest.cpp
	${CMAKE_SOURCE_DIR}/src/UploadPacketBuilder.cpp
	${CMAKE_SOURCE_DIR}/src/Packet.cpp
	${CMAKE_SOURCE_DIR}/src/MemFile.cpp
	${CMAKE_SOURCE_DIR}/src/SafeFile.cpp
	${CMAKE_SOURCE_DIR}/src/Tag.cpp
)
target_include_directories (UploadPacketBuilderTest PRIVATE
	${CMAKE_BINARY_DIR}
	${CMAKE_SOURCE_DIR}/src
	${CMAKE_SOURCE_DIR}/src/include
)
target_link_libraries (UploadPacketBuilderTest muleunit ZLIB::ZLIB)
add_test (NAME UploadPacketBuilderTest COMMAND UploadPacketBuilderTest)

if (ENABLE_UTP)
	add_executable (UtpContextTest
		UtpContextTest.cpp
		${CMAKE_SOURCE_DIR}/src/Packet.cpp
		${CMAKE_SOURCE_DIR}/src/Tag.cpp
		${CMAKE_SOURCE_DIR}/src/MemFile.cpp
		${CMAKE_SOURCE_DIR}/src/SafeFile.cpp
	)
	target_include_directories (UtpContextTest PRIVATE
		${CMAKE_BINARY_DIR}
		${CMAKE_SOURCE_DIR}/src
		${CMAKE_SOURCE_DIR}/src/include
	)
	target_link_libraries (UtpContextTest muleunit ZLIB::ZLIB)
	add_test (NAME UtpContextTest COMMAND UtpContextTest)

	# Drives the adapter through real libutp: the callbacks it registers cannot
	# be exercised by a double, because what is under test is libutp's own
	# dispatch and state machine reaching them.
	add_executable (UtpLibraryAdapterTest
		UtpLibraryAdapterTest.cpp
		${CMAKE_SOURCE_DIR}/src/UtpLibraryAdapter.cpp
		${CMAKE_SOURCE_DIR}/src/NetworkAddress.cpp
		${CMAKE_SOURCE_DIR}/src/RandomFunctions.cpp
		${CMAKE_SOURCE_DIR}/src/kademlia/utils/UInt128.cpp
	)
	target_include_directories (UtpLibraryAdapterTest PRIVATE
		${CMAKE_BINARY_DIR}
		${CMAKE_SOURCE_DIR}/src
		${CMAKE_SOURCE_DIR}/src/include
	)
	target_link_libraries (UtpLibraryAdapterTest muleunit Utp::Utp ${Boost_LIBRARIES} CRYPTOPP::CRYPTOPP)
	add_test (NAME UtpLibraryAdapterTest COMMAND UtpLibraryAdapterTest)
endif()

add_executable (CTagTest
	CTagTest.cpp
	${CMAKE_SOURCE_DIR}/src/SafeFile.cpp
	${CMAKE_SOURCE_DIR}/src/MemFile.cpp
	${CMAKE_SOURCE_DIR}/src/Tag.cpp
)

add_test (NAME CTagTest
	COMMAND CTagTest
)

target_include_directories (CTagTest
	PRIVATE ${CMAKE_BINARY_DIR}
	PRIVATE ${CMAKE_SOURCE_DIR}/src
	PRIVATE ${CMAKE_SOURCE_DIR}/src/include
)

target_link_libraries (CTagTest
	muleunit
)

# Shared ordered server-list sources, including live edits and large lists.
add_executable (ServerListSourcesTest ServerListSourcesTest.cpp)
target_include_directories (ServerListSourcesTest PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries (ServerListSourcesTest muleunit mulecommon)
add_test (NAME ServerListSourcesTest COMMAND ServerListSourcesTest)

# server.met reading, including files older aMule versions wrote with one tag too many declared
# for a server without a version. Same TU set as CTagTest.
add_executable (ServerMetTest
	ServerMetTest.cpp
	${CMAKE_SOURCE_DIR}/src/ServerMet.cpp
	${CMAKE_SOURCE_DIR}/src/SafeFile.cpp
	${CMAKE_SOURCE_DIR}/src/MemFile.cpp
	${CMAKE_SOURCE_DIR}/src/Tag.cpp
)

add_test (NAME ServerMetTest
	COMMAND ServerMetTest
)

target_include_directories (ServerMetTest
	PRIVATE ${CMAKE_BINARY_DIR}
	PRIVATE ${CMAKE_SOURCE_DIR}/src
	PRIVATE ${CMAKE_SOURCE_DIR}/src/include
)

target_link_libraries (ServerMetTest
	muleunit
)

# CValueMap is the incremental-update filter behind every EC tag that carries a
# value map. Its failure mode is silence -- a field wrongly judged unchanged
# just stops updating in the GUI -- so the contract is pinned here rather than
# left to a clean daemon run. Needs no app, no daemon and no database: the EC
# tag types and their generated codes are the whole dependency.
# How a peer's version is spelled. Each client project writes its own
# differently -- eMule letters the update (0.70b), eMule Plus omits zero
# components, lPhant counts its major one higher -- and the rendering used to
# exist twice: once in the handshake, once in the client-history rows, which
# re-derived it from the stored numeric and dropped every convention. The same
# peer could appear in one window under two versions depending only on whether
# it was online. Needs no app and no daemon.
add_executable (ClientVersionStringTest
	ClientVersionStringTest.cpp
	${CMAKE_SOURCE_DIR}/src/DataToText.cpp
	${CMAKE_SOURCE_DIR}/src/ClientVersionString.cpp
)

add_test (NAME ClientVersionStringTest
	COMMAND ClientVersionStringTest
)

target_include_directories (ClientVersionStringTest
	PRIVATE ${CMAKE_BINARY_DIR}
	PRIVATE ${CMAKE_SOURCE_DIR}/src
	PRIVATE ${CMAKE_SOURCE_DIR}/src/include
	PRIVATE ${CMAKE_SOURCE_DIR}/src/libs
)

target_link_libraries (ClientVersionStringTest
	muleunit
	mulecommon
)

# Naming a peer's software and version from what it told us.
add_executable (ClientSoftwareIdentityTest
	ClientSoftwareIdentityTest.cpp
	${CMAKE_SOURCE_DIR}/src/ClientSoftwareIdentity.cpp
	${CMAKE_SOURCE_DIR}/src/ClientVersionString.cpp
	${CMAKE_SOURCE_DIR}/src/DataToText.cpp
)

add_test (NAME ClientSoftwareIdentityTest
	COMMAND ClientSoftwareIdentityTest
)

target_include_directories (ClientSoftwareIdentityTest
	PRIVATE ${CMAKE_BINARY_DIR}
	PRIVATE ${CMAKE_SOURCE_DIR}/src
	PRIVATE ${CMAKE_SOURCE_DIR}/src/include
	PRIVATE ${CMAKE_SOURCE_DIR}/src/libs
)

target_link_libraries (ClientSoftwareIdentityTest
	muleunit
	mulecommon
)

# amulegui's preferences commit: only the fields the user changed reach the core, so values
# another EC client set are not written back (#1659). EC tag types only, no app.
add_executable (ECPrefsDiffTest
	ECPrefsDiffTest.cpp
	${CMAKE_SOURCE_DIR}/src/ECPrefsDiff.cpp
	# See the note on CValueMapTest below.
	${CMAKE_SOURCE_DIR}/src/LoggerConsole.cpp
)

add_test (NAME ECPrefsDiffTest
	COMMAND ECPrefsDiffTest
)

target_include_directories (ECPrefsDiffTest
	PRIVATE ${CMAKE_BINARY_DIR}
	PRIVATE ${CMAKE_SOURCE_DIR}/src
	PRIVATE ${CMAKE_SOURCE_DIR}/src/include
	PRIVATE ${CMAKE_SOURCE_DIR}/src/libs
	PRIVATE ${CMAKE_BINARY_DIR}/src/libs
	PRIVATE ${CMAKE_BINARY_DIR}/src/libs/ec/cpp
)

target_link_libraries (ECPrefsDiffTest
	muleunit
	ec
	mulecommon
)

# amulecmd download status text, using synthetic EC tags without a live core.
add_executable (ECPartFileStatusTest
	ECPartFileStatusTest.cpp
	# ECSpecialTags.cpp also contains the statistics-tree text formatter.
	${CMAKE_SOURCE_DIR}/src/OtherFunctions.cpp
	${CMAKE_SOURCE_DIR}/src/kademlia/utils/UInt128.cpp
	${CMAKE_SOURCE_DIR}/src/LoggerConsole.cpp
)
add_test (NAME ECPartFileStatusTest COMMAND ECPartFileStatusTest)
target_include_directories (ECPartFileStatusTest PRIVATE
	${CMAKE_BINARY_DIR}
	${CMAKE_SOURCE_DIR}/src
	${CMAKE_SOURCE_DIR}/src/include
	${CMAKE_SOURCE_DIR}/src/libs
	${CMAKE_BINARY_DIR}/src/libs
	${CMAKE_BINARY_DIR}/src/libs/ec/cpp
)
target_link_libraries (ECPartFileStatusTest muleunit ec mulecommon mulesocket)

add_executable (ECIdDiffTest
	ECIdDiffTest.cpp
	# See the note on CValueMapTest below: libec.a references DoECLogLine /
	# theLogger unconditionally in Debug, so the no-op definitions have to be
	# linked in or only the Debug matrix entries fail.
	${CMAKE_SOURCE_DIR}/src/LoggerConsole.cpp
)

add_test (NAME ECIdDiffTest
	COMMAND ECIdDiffTest
)

target_include_directories (ECIdDiffTest
	PRIVATE ${CMAKE_BINARY_DIR}
	PRIVATE ${CMAKE_SOURCE_DIR}/src
	PRIVATE ${CMAKE_SOURCE_DIR}/src/include
	PRIVATE ${CMAKE_SOURCE_DIR}/src/libs
	PRIVATE ${CMAKE_BINARY_DIR}/src/libs
	PRIVATE ${CMAKE_BINARY_DIR}/src/libs/ec/cpp
)

target_link_libraries (ECIdDiffTest
	muleunit
	ec
	mulecommon
)

# A cleartext packet after a sealed one is rejected on every read path, SendRecvPacket included.
add_executable (ECSessionSealTest
	ECSessionSealTest.cpp
	# See the note on CValueMapTest below.
	${CMAKE_SOURCE_DIR}/src/LoggerConsole.cpp
)

add_test (NAME ECSessionSealTest
	COMMAND ECSessionSealTest
)

target_include_directories (ECSessionSealTest
	PRIVATE ${CMAKE_BINARY_DIR}
	PRIVATE ${CMAKE_SOURCE_DIR}/src
	PRIVATE ${CMAKE_SOURCE_DIR}/src/include
	PRIVATE ${CMAKE_SOURCE_DIR}/src/libs
	PRIVATE ${CMAKE_BINARY_DIR}/src/libs
	PRIVATE ${CMAKE_BINARY_DIR}/src/libs/ec/cpp
)

target_link_libraries (ECSessionSealTest
	muleunit
	ec
	mulecommon
	CRYPTOPP::CRYPTOPP
)

# amulecmd's `progress` output. The daemon answers EC_OP_SEARCH_PROGRESS in
# three shapes and the client does not choose which: advertising the union
# capability alongside multi-search is what decides it. Reading one shape as
# another is invisible -- a top-level tag that is not there reads as zero, so
# `progress` reported 0 % for every search whatever it was doing (#1126).
# Needs no app and no daemon: the EC tag types are the whole dependency.
add_executable (SearchProgressReportTest
	SearchProgressReportTest.cpp
	${CMAKE_SOURCE_DIR}/src/SearchProgressReport.cpp
	# As for ECIdDiffTest: libec.a references DoECLogLine / theLogger
	# unconditionally in Debug, so the no-op definitions have to be linked in.
	${CMAKE_SOURCE_DIR}/src/LoggerConsole.cpp
)

add_test (NAME SearchProgressReportTest
	COMMAND SearchProgressReportTest
)

target_include_directories (SearchProgressReportTest
	PRIVATE ${CMAKE_BINARY_DIR}
	PRIVATE ${CMAKE_SOURCE_DIR}/src
	PRIVATE ${CMAKE_SOURCE_DIR}/src/include
	PRIVATE ${CMAKE_SOURCE_DIR}/src/libs
	PRIVATE ${CMAKE_BINARY_DIR}/src/libs
	PRIVATE ${CMAKE_BINARY_DIR}/src/libs/ec/cpp
)

target_link_libraries (SearchProgressReportTest
	muleunit
	ec
	mulecommon
)

add_executable (ECSocketFlagsTest
	ECSocketFlagsTest.cpp
	# As for ECIdDiffTest: libec.a references DoECLogLine / theLogger
	# unconditionally in Debug, so the no-op definitions have to be linked in.
	${CMAKE_SOURCE_DIR}/src/LoggerConsole.cpp
)

add_test (NAME ECSocketFlagsTest
	COMMAND ECSocketFlagsTest
)

target_include_directories (ECSocketFlagsTest
	PRIVATE ${CMAKE_BINARY_DIR}
	PRIVATE ${CMAKE_SOURCE_DIR}/src
	PRIVATE ${CMAKE_SOURCE_DIR}/src/include
	PRIVATE ${CMAKE_SOURCE_DIR}/src/libs
	PRIVATE ${CMAKE_BINARY_DIR}/src/libs
	PRIVATE ${CMAKE_BINARY_DIR}/src/libs/ec/cpp
)

target_link_libraries (ECSocketFlagsTest
	muleunit
	ec
	mulecommon
)

add_executable (ECTagDepthTest
	ECTagDepthTest.cpp
	# As for ECIdDiffTest: libec.a references DoECLogLine / theLogger
	# unconditionally in Debug, so the no-op definitions have to be linked in.
	${CMAKE_SOURCE_DIR}/src/LoggerConsole.cpp
)

add_test (NAME ECTagDepthTest
	COMMAND ECTagDepthTest
)

target_include_directories (ECTagDepthTest
	PRIVATE ${CMAKE_BINARY_DIR}
	PRIVATE ${CMAKE_SOURCE_DIR}/src
	PRIVATE ${CMAKE_SOURCE_DIR}/src/include
	PRIVATE ${CMAKE_SOURCE_DIR}/src/libs
	PRIVATE ${CMAKE_BINARY_DIR}/src/libs
	PRIVATE ${CMAKE_BINARY_DIR}/src/libs/ec/cpp
)

target_link_libraries (ECTagDepthTest
	muleunit
	ec
	mulecommon
)

add_executable (CValueMapTest
	CValueMapTest.cpp
	# LoggerConsole.cpp provides the no-op DoECLogLine + theLogger symbols that
	# libec.a's Debug build references unconditionally (ECPacket / ECSocket /
	# ECTag debug-print paths). Release preprocesses those calls to
	# `do {} while(0)` via the ECLog.h define, so the symbols are unused there
	# and only the Debug matrix entries fail to link. Same reason RefresherTest
	# pulls this TU in.
	${CMAKE_SOURCE_DIR}/src/LoggerConsole.cpp
)

add_test (NAME CValueMapTest
	COMMAND CValueMapTest
)

target_include_directories (CValueMapTest
	PRIVATE ${CMAKE_BINARY_DIR}
	PRIVATE ${CMAKE_SOURCE_DIR}/src
	PRIVATE ${CMAKE_SOURCE_DIR}/src/include
	PRIVATE ${CMAKE_SOURCE_DIR}/src/libs
	PRIVATE ${CMAKE_BINARY_DIR}/src/libs
	PRIVATE ${CMAKE_BINARY_DIR}/src/libs/ec/cpp
)

target_link_libraries (CValueMapTest
	muleunit
	ec
	mulecommon
)

# Where a preferences page sits in the sidebar while other pages are hidden: the
# row is the page's position among the pages shown, not its pages[] index.
# Header-only, so it needs no wx and no GUI.
add_executable (PrefsPageRowsTest
	PrefsPageRowsTest.cpp
)

add_test (NAME PrefsPageRowsTest
	COMMAND PrefsPageRowsTest
)

target_include_directories (PrefsPageRowsTest
	PRIVATE ${CMAKE_BINARY_DIR}
	PRIVATE ${CMAKE_SOURCE_DIR}/src
	PRIVATE ${CMAKE_SOURCE_DIR}/src/include
)

target_link_libraries (PrefsPageRowsTest
	muleunit
	mulecommon
)

# Matching for the preferences search box: case- and accent-insensitive, every
# word required. Header-only, so it needs nothing beyond wxBase.
add_muleunit_test (PrefsSearchTest)

# The banned-address record. Owns the map CClientList used to keep inline, and
# reports whether each operation actually changed it -- which is the whole
# reason it exists, since the caller increments a statistic on that answer.
# Header-only and takes the tick as a parameter, so ban expiry is a call rather
# than a wait, and no part of it needs theApp.
add_executable (BanRecordTest
	BanRecordTest.cpp
)

add_test (NAME BanRecordTest
	COMMAND BanRecordTest
)

target_include_directories (BanRecordTest
	PRIVATE ${CMAKE_BINARY_DIR}
	PRIVATE ${CMAKE_SOURCE_DIR}/src
	PRIVATE ${CMAKE_SOURCE_DIR}/src/include
)

target_link_libraries (BanRecordTest
	muleunit
)

# The internal address type: byte order in the signature, absence distinct
# from 0.0.0.0, explicit failure instead of truncation, and a total order so
# the type can be a map key. The type stores its own sixteen octets and a
# family tag rather than an asio address, which is what keeps this target
# free of the app and the daemon -- only NetworkAddress.cpp below still
# compiles Boost.Asio.
add_executable (NetworkAddressTest
	NetworkAddressTest.cpp
	# A second unit including NetworkAddress.h, so the linkage of the exclusion
	# table is observable: without `inline` the table is internal to each unit
	# and the two addresses differ.
	NetworkAddressTableLinkage.cpp
	# CNetworkAddress::FromString/ToString live in NetworkAddress.cpp: they are
	# the only part of the type that still compiles Boost.Asio, and keeping them
	# out of the header is what stops asio reaching most of src/. Every target
	# that touches an address therefore has to link this TU -- the type is no
	# longer header-only.
	${CMAKE_SOURCE_DIR}/src/NetworkAddress.cpp
)

add_test (NAME NetworkAddressTest
	COMMAND NetworkAddressTest
)

target_include_directories (NetworkAddressTest
	PRIVATE ${CMAKE_BINARY_DIR}
	PRIVATE ${CMAKE_SOURCE_DIR}/src
	PRIVATE ${CMAKE_SOURCE_DIR}/src/include
)

target_link_libraries (NetworkAddressTest
	muleunit
	${Boost_LIBRARIES}
)

# Exercise the same byte-buffer parser as RecvFrom without constructing sockets
# or linking Proxy.cpp's application-dependent negotiation state machines.
add_executable (ProxyTest
	ProxyTest.cpp
	${CMAKE_SOURCE_DIR}/src/NetworkAddress.cpp
)
add_test (NAME ProxyTest COMMAND ProxyTest)
target_include_directories (ProxyTest PRIVATE
	${CMAKE_BINARY_DIR}
	${CMAKE_SOURCE_DIR}/src
	${CMAKE_SOURCE_DIR}/src/include
)
target_link_libraries (ProxyTest muleunit ${Boost_LIBRARIES} wxWidgets::NET)

# Peer identity: what makes two peers the same peer once a peer can be IPv6, how
# much of an IPv6 address a rate limit counts against, and how far an inbound
# datagram can be routed. All decision logic over CNetworkAddress, so it is
# testable without an app -- which is why it lives in a header of its own rather
# than inside CClientList.
add_executable (PeerAddressingTest
	PeerAddressingTest.cpp
	# CNetworkAddress::FromString/ToString live in NetworkAddress.cpp: they are
	# the only part of the type that still compiles Boost.Asio, and keeping them
	# out of the header is what stops asio reaching most of src/. Every target
	# whose include closure touches NetworkAddress.h therefore has to link this
	# TU -- the type is no longer header-only.
	${CMAKE_SOURCE_DIR}/src/NetworkAddress.cpp
)

add_test (NAME PeerAddressingTest
	COMMAND PeerAddressingTest
)

target_include_directories (PeerAddressingTest
	PRIVATE ${CMAKE_BINARY_DIR}
	PRIVATE ${CMAKE_SOURCE_DIR}/src
	PRIVATE ${CMAKE_SOURCE_DIR}/src/include
)

target_link_libraries (PeerAddressingTest
	muleunit
	${Boost_LIBRARIES}
)

# Two peers replay every connection history up to four steps through the identity rules, and each
# reask the downloader then sends is checked against what the uploader can match.
add_executable (UdpReaskModelTest
	UdpReaskModelTest.cpp
	${CMAKE_SOURCE_DIR}/src/NetworkAddress.cpp
)

add_test (NAME UdpReaskModelTest
	COMMAND UdpReaskModelTest
)

target_include_directories (UdpReaskModelTest
	PRIVATE ${CMAKE_BINARY_DIR}
	PRIVATE ${CMAKE_SOURCE_DIR}/src
	PRIVATE ${CMAKE_SOURCE_DIR}/src/include
)

target_link_libraries (UdpReaskModelTest
	muleunit
	${Boost_LIBRARIES}
)

# Which queued download source a UDP reply belongs to. The comparison is a pure function over
# CNetworkAddress in DownloadQueue.h, so it is testable without CDownloadQueue or the application:
# only the header is included, no symbol of the queue is linked.
add_executable (DownloadQueueUdpMatchTest
	DownloadQueueUdpMatchTest.cpp
	${CMAKE_SOURCE_DIR}/src/NetworkAddress.cpp
)

add_test (NAME DownloadQueueUdpMatchTest
	COMMAND DownloadQueueUdpMatchTest
)

target_include_directories (DownloadQueueUdpMatchTest
	PRIVATE ${CMAKE_BINARY_DIR}
	PRIVATE ${CMAKE_SOURCE_DIR}/src
	PRIVATE ${CMAKE_SOURCE_DIR}/src/include
	PRIVATE ${CMAKE_SOURCE_DIR}/src/libs
	PRIVATE ${CMAKE_BINARY_DIR}/src/libs
)

target_link_libraries (DownloadQueueUdpMatchTest
	muleunit
	mulecommon
	wxWidgets::BASE
	${Boost_LIBRARIES}
)

# The ed2k UDP key a receiver derives from the datagram source. The decrypt itself needs the
# application, so this pins the key layouts it calls into and round-trips them through the
# production RC4 buffer and MD5.
add_executable (EncryptedDatagramSocketTest
	EncryptedDatagramSocketTest.cpp
	${CMAKE_SOURCE_DIR}/src/NetworkAddress.cpp
	${CMAKE_SOURCE_DIR}/src/RC4Encrypt.cpp
	${CMAKE_SOURCE_DIR}/src/MemFile.cpp
	${CMAKE_SOURCE_DIR}/src/SafeFile.cpp
	${CMAKE_SOURCE_DIR}/src/Tag.cpp
)

add_test (NAME EncryptedDatagramSocketTest
	COMMAND EncryptedDatagramSocketTest
)

target_include_directories (EncryptedDatagramSocketTest
	PRIVATE ${CMAKE_BINARY_DIR}
	PRIVATE ${CMAKE_SOURCE_DIR}/src
	PRIVATE ${CMAKE_SOURCE_DIR}/src/include
)

target_link_libraries (EncryptedDatagramSocketTest
	muleunit
	mulecommon
	CRYPTOPP::CRYPTOPP
	${Boost_LIBRARIES}
)

# How a client is contacted, decided without the application.
add_executable (ContactDialPolicyTest
	ContactDialPolicyTest.cpp
	${CMAKE_SOURCE_DIR}/src/NetworkAddress.cpp
)

add_test (NAME ContactDialPolicyTest
	COMMAND ContactDialPolicyTest
)

target_include_directories (ContactDialPolicyTest
	PRIVATE ${CMAKE_BINARY_DIR}
	PRIVATE ${CMAKE_SOURCE_DIR}/src
	PRIVATE ${CMAKE_SOURCE_DIR}/src/include
)

target_link_libraries (ContactDialPolicyTest
	muleunit
	${Boost_LIBRARIES}
)

# Which address a Kad source result is contacted on, without the application.
add_executable (KadSourceAddressPolicyTest
	KadSourceAddressPolicyTest.cpp
	${CMAKE_SOURCE_DIR}/src/NetworkAddress.cpp
)

add_test (NAME KadSourceAddressPolicyTest
	COMMAND KadSourceAddressPolicyTest
)

target_include_directories (KadSourceAddressPolicyTest
	PRIVATE ${CMAKE_BINARY_DIR}
	PRIVATE ${CMAKE_SOURCE_DIR}/src
	PRIVATE ${CMAKE_SOURCE_DIR}/src/include
)

target_link_libraries (KadSourceAddressPolicyTest
	muleunit
	${Boost_LIBRARIES}
)

# OP_FOUNDSOURCES / OP_FOUNDSOURCES_OBFU source record parsing, without the application.
add_executable (ServerSourceRecordsTest ServerSourceRecordsTest.cpp)
add_test (NAME ServerSourceRecordsTest COMMAND ServerSourceRecordsTest)
target_include_directories (ServerSourceRecordsTest PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries (ServerSourceRecordsTest muleunit mulecommon)

# Global source request queue for one server, without the application.
add_executable (GlobalSourceQueueTest GlobalSourceQueueTest.cpp)
add_test (NAME GlobalSourceQueueTest COMMAND GlobalSourceQueueTest)
target_include_directories (GlobalSourceQueueTest PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/src/include)
target_link_libraries (GlobalSourceQueueTest muleunit mulecommon)

add_executable (RefillTest RefillTest.cpp)
add_test (NAME RefillTest COMMAND RefillTest)
target_include_directories (RefillTest PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/src/include)
target_link_libraries (RefillTest muleunit mulecommon)

# Which address an OP_FOUNDSOURCES / OP_FOUNDSOURCES_OBFU sentinel source is contacted on, without
# the application.
add_executable (ServerIPv6SourcePolicyTest
	ServerIPv6SourcePolicyTest.cpp
	${CMAKE_SOURCE_DIR}/src/NetworkAddress.cpp
)

add_test (NAME ServerIPv6SourcePolicyTest
	COMMAND ServerIPv6SourcePolicyTest
)

target_include_directories (ServerIPv6SourcePolicyTest
	PRIVATE ${CMAKE_BINARY_DIR}
	PRIVATE ${CMAKE_SOURCE_DIR}/src
	PRIVATE ${CMAKE_SOURCE_DIR}/src/include
)

target_link_libraries (ServerIPv6SourcePolicyTest
	muleunit
	${Boost_LIBRARIES}
)

# Whether an eD2k login should carry CT_MOD_IP_V6 and the CT_SERVER_FLAGS 0x1000 bit, without the
# application.
add_executable (ServerLoginIPv6Test ServerLoginIPv6Test.cpp)
add_test (NAME ServerLoginIPv6Test COMMAND ServerLoginIPv6Test)
target_include_directories (ServerLoginIPv6Test PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries (ServerLoginIPv6Test muleunit mulecommon)

# Whether to send OP_IPV6_UPDATE on a server connection and its 16-byte payload, without the
# application.
add_executable (ServerIPv6UpdateTest ServerIPv6UpdateTest.cpp)
add_test (NAME ServerIPv6UpdateTest COMMAND ServerIPv6UpdateTest)
target_include_directories (ServerIPv6UpdateTest PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/src/include)
target_link_libraries (ServerIPv6UpdateTest muleunit mulecommon)

# What a Kad request without a receiver key means, without the listener or the application.
add_muleunit_test (KadReceiverKeyPolicyTest)

# Which copy of a duplicate source keeps the Kad buddy (#2455).
add_muleunit_test (KadBuddyMergePolicyTest)

# Whether a client found by address and port is another peer behind the same NAT.
add_muleunit_test (ClientMatchPolicyTest)

# The order a download source's contact routes are tried in, and moving on after a failure.
add_muleunit_test (SourceRoutePolicyTest)

# The steps of a LowID-to-LowID contact: the round's first step and the retry. Built in every
# build, as NatCallbackTest is: its timers come from NatCallback.h.
add_muleunit_test (LowToLowContactPlanTest)
target_compile_definitions (LowToLowContactPlanTest PRIVATE ENABLE_NAT_TRAVERSAL)

# The transitions of a source's contact state. Built in every build, as LowToLowContactPlanTest is.
add_executable (SourceContactStateTest
	SourceContactStateTest.cpp
	${CMAKE_SOURCE_DIR}/src/NetworkAddress.cpp
)
add_test (NAME SourceContactStateTest COMMAND SourceContactStateTest)
target_include_directories (SourceContactStateTest
	PRIVATE ${CMAKE_BINARY_DIR}
	PRIVATE ${CMAKE_SOURCE_DIR}/src
	PRIVATE ${CMAKE_SOURCE_DIR}/src/include
)
target_compile_definitions (SourceContactStateTest PRIVATE ENABLE_NAT_TRAVERSAL)
target_link_libraries (SourceContactStateTest muleunit mulecommon ${Boost_LIBRARIES})

# Every history of a source record up to four steps, and each route a contact then takes checked
# against what the source said last.
add_executable (SourceRecordModelTest
	SourceRecordModelTest.cpp
	${CMAKE_SOURCE_DIR}/src/NetworkAddress.cpp
)

add_test (NAME SourceRecordModelTest
	COMMAND SourceRecordModelTest
)

target_include_directories (SourceRecordModelTest
	PRIVATE ${CMAKE_BINARY_DIR}
	PRIVATE ${CMAKE_SOURCE_DIR}/src
	PRIVATE ${CMAKE_SOURCE_DIR}/src/include
)

target_link_libraries (SourceRecordModelTest
	muleunit
	${Boost_LIBRARIES}
)

# Which SSDP locations the UPnP control point uses for the port mapping actions.
add_muleunit_test (UPnPLocationPolicyTest)

# Canonical address matching for upload-queue UDP lookups, without the application.
add_executable (UploadQueueAddressPolicyTest
	UploadQueueAddressPolicyTest.cpp
	${CMAKE_SOURCE_DIR}/src/NetworkAddress.cpp
)
add_test (NAME UploadQueueAddressPolicyTest COMMAND UploadQueueAddressPolicyTest)
target_include_directories (UploadQueueAddressPolicyTest PRIVATE
	${CMAKE_BINARY_DIR}
	${CMAKE_SOURCE_DIR}/src
	${CMAKE_SOURCE_DIR}/src/include
)
target_link_libraries (UploadQueueAddressPolicyTest muleunit ${Boost_LIBRARIES})

# Address families: which families sockets are opened in, and the refusal that
# never falls back to the other family. Header-only policy over CNetworkAddress,
# so it is testable without an app; NetworkAddress.cpp is linked for
# FromString/ToString exactly as the two suites above do.
add_executable (AddressFamilyPolicyTest
	AddressFamilyPolicyTest.cpp
	${CMAKE_SOURCE_DIR}/src/NetworkAddress.cpp
)

add_test (NAME AddressFamilyPolicyTest
	COMMAND AddressFamilyPolicyTest
)

target_include_directories (AddressFamilyPolicyTest
	PRIVATE ${CMAKE_BINARY_DIR}
	PRIVATE ${CMAKE_SOURCE_DIR}/src
	PRIVATE ${CMAKE_SOURCE_DIR}/src/include
)

target_link_libraries (AddressFamilyPolicyTest
	muleunit
	${Boost_LIBRARIES}
)

add_executable (CUInt128Test
	CUInt128Test.cpp
	${CMAKE_SOURCE_DIR}/src/kademlia/utils/UInt128.cpp
)

add_test (NAME CUInt128Test
	COMMAND CUInt128Test
)

target_include_directories (CUInt128Test
	PRIVATE ${CMAKE_SOURCE_DIR}/src
)

target_link_libraries (CUInt128Test
	muleunit
)

# The AICH-hash carriage Kad protocol version 0x09 added to keyword storage.
# CKadAICHHashList is deliberately written against a plain 20-byte array rather
# than CAICHHash, so the codec that pins TAG_KADAICHHASHRESULT's byte layout can
# be tested without dragging in SHAHashSet.cpp and the whole file machinery
# behind it.
add_executable (KadAICHHashListTest
	KadAICHHashListTest.cpp
	${CMAKE_SOURCE_DIR}/src/kademlia/kademlia/AICHHashList.cpp
)

add_test (NAME KadAICHHashListTest
	COMMAND KadAICHHashListTest
)

target_include_directories (KadAICHHashListTest
	PRIVATE ${CMAKE_BINARY_DIR}
	PRIVATE ${CMAKE_SOURCE_DIR}/src
	PRIVATE ${CMAKE_SOURCE_DIR}/src/include
)

target_link_libraries (KadAICHHashListTest
	muleunit
	mulecommon
)

# The single-byte tag count in a Kad search answer. CEntry/CKeyEntry pull in
# nothing from the Kad core at link time -- every CIndexed reference in Entry.cpp
# is in a comment -- so the writer can be driven directly and the answer parsed
# back with the same CFileDataIO the receiver uses.
add_executable (KadEntryTagListTest
	KadEntryTagListTest.cpp
	${CMAKE_SOURCE_DIR}/src/kademlia/kademlia/Entry.cpp
	${CMAKE_SOURCE_DIR}/src/kademlia/kademlia/AICHHashList.cpp
	${CMAKE_SOURCE_DIR}/src/SafeFile.cpp
	${CMAKE_SOURCE_DIR}/src/MemFile.cpp
	${CMAKE_SOURCE_DIR}/src/Tag.cpp
	${CMAKE_SOURCE_DIR}/src/GetTickCount.cpp
	# As for CValueMapTest: the no-op DoECLogLine / theLogger definitions, which
	# Entry.cpp's AddDebugLogLine* calls resolve against in a Debug build.
	${CMAKE_SOURCE_DIR}/src/LoggerConsole.cpp
	KadPrefsStub.cpp
)

add_test (NAME KadEntryTagListTest
	COMMAND KadEntryTagListTest
)

target_include_directories (KadEntryTagListTest
	PRIVATE ${CMAKE_BINARY_DIR}
	PRIVATE ${CMAKE_SOURCE_DIR}/src
	PRIVATE ${CMAKE_SOURCE_DIR}/src/include
)

target_link_libraries (KadEntryTagListTest
	muleunit
	mulecommon
)

# GHSA-52mv: the Kad keyword match runs within a work budget shared by all entries of one
# request, and the search tree parser limits nodes and depth. Like KadEntryTagListTest, this
# links Entry.cpp and the parser alone, not the Kad index.
add_executable (KadSearchMatchTest
	KadSearchMatchTest.cpp
	${CMAKE_SOURCE_DIR}/src/kademlia/kademlia/Entry.cpp
	${CMAKE_SOURCE_DIR}/src/kademlia/net/SearchExpression.cpp
	${CMAKE_SOURCE_DIR}/src/kademlia/kademlia/AICHHashList.cpp
	${CMAKE_SOURCE_DIR}/src/SafeFile.cpp
	${CMAKE_SOURCE_DIR}/src/MemFile.cpp
	${CMAKE_SOURCE_DIR}/src/Tag.cpp
	${CMAKE_SOURCE_DIR}/src/GetTickCount.cpp
	${CMAKE_SOURCE_DIR}/src/LoggerConsole.cpp
	KadPrefsStub.cpp
)

add_test (NAME KadSearchMatchTest
	COMMAND KadSearchMatchTest
)

target_include_directories (KadSearchMatchTest
	PRIVATE ${CMAKE_BINARY_DIR}
	PRIVATE ${CMAKE_SOURCE_DIR}/src
	PRIVATE ${CMAKE_SOURCE_DIR}/src/include
)

target_link_libraries (KadSearchMatchTest
	muleunit
	mulecommon
)

# The adaptive Kad response-time ceiling. CFastKad takes "now" as a parameter
# rather than reading a clock, which is what lets the cold start, a known series
# of samples, the eviction rule and the window bound all be pinned without
# waiting.
add_executable (FastKadTest
	FastKadTest.cpp
	${CMAKE_SOURCE_DIR}/src/kademlia/net/FastKad.cpp
)

add_test (NAME FastKadTest
	COMMAND FastKadTest
)

target_include_directories (FastKadTest
	PRIVATE ${CMAKE_BINARY_DIR}
	PRIVATE ${CMAKE_SOURCE_DIR}/src
	PRIVATE ${CMAKE_SOURCE_DIR}/src/include
)

target_link_libraries (FastKadTest
	muleunit
	mulecommon
)

# The Kad identity protections: the one-hour identity-change interval, the
# problematic list, the per-address ban and the bounds on all three tables.
# Same reasoning as FastKad -- every entry point takes the time, so a four-hour
# ban expiry is a single call rather than an untestable wait.
add_executable (SafeKadTest
	SafeKadTest.cpp
	${CMAKE_SOURCE_DIR}/src/kademlia/net/SafeKad.cpp
	${CMAKE_SOURCE_DIR}/src/kademlia/utils/UInt128.cpp
)

add_test (NAME SafeKadTest
	COMMAND SafeKadTest
)

target_include_directories (SafeKadTest
	PRIVATE ${CMAKE_BINARY_DIR}
	PRIVATE ${CMAKE_SOURCE_DIR}/src
	PRIVATE ${CMAKE_SOURCE_DIR}/src/include
)

target_link_libraries (SafeKadTest
	muleunit
	mulecommon
)

# CFileAutoClose's known size, used by the main thread's part-file size checks.
add_executable (FileAutoCloseTest
	FileAutoCloseTest.cpp
	${CMAKE_SOURCE_DIR}/src/FileAutoClose.cpp
	${CMAKE_SOURCE_DIR}/src/SafeFile.cpp
	${CMAKE_SOURCE_DIR}/src/CFile.cpp
	${CMAKE_SOURCE_DIR}/src/MemFile.cpp
	${CMAKE_SOURCE_DIR}/src/kademlia/utils/UInt128.cpp
	${CMAKE_SOURCE_DIR}/src/Tag.cpp
	${CMAKE_SOURCE_DIR}/src/libs/common/Path.cpp
)
add_test (NAME FileAutoCloseTest COMMAND FileAutoCloseTest)
target_include_directories (FileAutoCloseTest PRIVATE
	${CMAKE_BINARY_DIR}
	${CMAKE_SOURCE_DIR}/src
	${CMAKE_SOURCE_DIR}/src/include
)
target_link_libraries (FileAutoCloseTest muleunit)

# File-area flush errors retain their buffers and reach the existing write retry path.
add_executable (FileAreaTest
	FileAreaTest.cpp
	${CMAKE_SOURCE_DIR}/src/FileArea.cpp
	${CMAKE_SOURCE_DIR}/src/FileAutoClose.cpp
	${CMAKE_SOURCE_DIR}/src/SafeFile.cpp
	${CMAKE_SOURCE_DIR}/src/CFile.cpp
	${CMAKE_SOURCE_DIR}/src/MemFile.cpp
	${CMAKE_SOURCE_DIR}/src/kademlia/utils/UInt128.cpp
	${CMAKE_SOURCE_DIR}/src/Tag.cpp
	${CMAKE_SOURCE_DIR}/src/libs/common/Path.cpp
)
add_test (NAME FileAreaTest COMMAND FileAreaTest)
target_include_directories (FileAreaTest PRIVATE
	${CMAKE_BINARY_DIR}
	${CMAKE_SOURCE_DIR}/src
	${CMAKE_SOURCE_DIR}/src/include
)
target_link_libraries (FileAreaTest muleunit)

if (CMAKE_SYSTEM_NAME STREQUAL "Linux")
	set_property (TARGET FileAreaTest APPEND_STRING PROPERTY LINK_FLAGS " -Wl,--wrap=msync")
	target_compile_definitions (FileAreaTest PRIVATE AMULE_TEST_WRAP_MSYNC=1)
endif ()

# The tagged files under kadkeywords.dat and kadseeds.dat.
set (KAD_PUBLISH_FILE_SOURCES
	${CMAKE_SOURCE_DIR}/src/SafeFile.cpp
	${CMAKE_SOURCE_DIR}/src/CFile.cpp
	${CMAKE_SOURCE_DIR}/src/MemFile.cpp
	${CMAKE_SOURCE_DIR}/src/kademlia/utils/UInt128.cpp
	${CMAKE_SOURCE_DIR}/src/Tag.cpp
	${CMAKE_SOURCE_DIR}/src/LoggerConsole.cpp
	${CMAKE_SOURCE_DIR}/src/libs/common/Path.cpp
)

# kadkeywords.dat, on a CMemFile.
add_muleunit_test (KadKeywordPublishTimesTest ${CMAKE_SOURCE_DIR}/src/KadKeywordPublishTimes.cpp ${KAD_PUBLISH_FILE_SOURCES})

# kadseeds.dat, on a CMemFile.
add_muleunit_test (KadPublishSeedsTest ${CMAKE_SOURCE_DIR}/src/KadPublishSeeds.cpp ${KAD_PUBLISH_FILE_SOURCES})

add_executable (PartFileBufferingTest PartFileBufferingTest.cpp)
add_test (NAME PartFileBufferingTest COMMAND PartFileBufferingTest)
target_include_directories (PartFileBufferingTest PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries (PartFileBufferingTest muleunit mulecommon)

add_executable (FileDataIOTest
	FileDataIOTest.cpp
	${CMAKE_SOURCE_DIR}/src/SafeFile.cpp
	${CMAKE_SOURCE_DIR}/src/CFile.cpp
	${CMAKE_SOURCE_DIR}/src/MemFile.cpp
	${CMAKE_SOURCE_DIR}/src/kademlia/utils/UInt128.cpp
	${CMAKE_SOURCE_DIR}/src/Tag.cpp
	${CMAKE_SOURCE_DIR}/src/libs/common/Path.cpp
)

add_test (NAME FileDataIOTest
	COMMAND FileDataIOTest
)

target_include_directories (FileDataIOTest
	PRIVATE ${CMAKE_BINARY_DIR}
	PRIVATE ${CMAKE_SOURCE_DIR}/src
	PRIVATE ${CMAKE_SOURCE_DIR}/src/include
)

target_link_libraries (FileDataIOTest
	muleunit
)

add_executable (FreeSpaceSamplesTest
	FreeSpaceSamplesTest.cpp
	${CMAKE_SOURCE_DIR}/src/FreeSpaceSamples.cpp
	${CMAKE_SOURCE_DIR}/src/libs/common/Path.cpp
)

add_test (NAME FreeSpaceSamplesTest
	COMMAND FreeSpaceSamplesTest
)

target_include_directories (FreeSpaceSamplesTest
	PRIVATE ${CMAKE_BINARY_DIR}
	PRIVATE ${CMAKE_SOURCE_DIR}/src
	PRIVATE ${CMAKE_SOURCE_DIR}/src/include
)

target_link_libraries (FreeSpaceSamplesTest
	muleunit
)

add_executable (PartMetWriterTest
	PartMetWriterTest.cpp
	${CMAKE_SOURCE_DIR}/src/PartMetWriter.cpp
	${CMAKE_SOURCE_DIR}/src/SafeFile.cpp
	${CMAKE_SOURCE_DIR}/src/CFile.cpp
	${CMAKE_SOURCE_DIR}/src/MemFile.cpp
	${CMAKE_SOURCE_DIR}/src/kademlia/utils/UInt128.cpp
	${CMAKE_SOURCE_DIR}/src/Tag.cpp
	${CMAKE_SOURCE_DIR}/src/libs/common/Path.cpp
)

add_test (NAME PartMetWriterTest
	COMMAND PartMetWriterTest
)

target_include_directories (PartMetWriterTest
	PRIVATE ${CMAKE_BINARY_DIR}
	PRIVATE ${CMAKE_SOURCE_DIR}/src
	PRIVATE ${CMAKE_SOURCE_DIR}/src/include
)

target_link_libraries (PartMetWriterTest
	muleunit
)

add_executable (CloneFileTest
	CloneFileTest.cpp
	${CMAKE_SOURCE_DIR}/src/SafeFile.cpp
	${CMAKE_SOURCE_DIR}/src/CFile.cpp
	${CMAKE_SOURCE_DIR}/src/MemFile.cpp
	${CMAKE_SOURCE_DIR}/src/kademlia/utils/UInt128.cpp
	${CMAKE_SOURCE_DIR}/src/Tag.cpp
	${CMAKE_SOURCE_DIR}/src/libs/common/Path.cpp
)

add_test (NAME CloneFileTest
	COMMAND CloneFileTest
)

target_include_directories (CloneFileTest
	PRIVATE ${CMAKE_BINARY_DIR}
	PRIVATE ${CMAKE_SOURCE_DIR}/src
	PRIVATE ${CMAKE_SOURCE_DIR}/src/include
)

target_link_libraries (CloneFileTest
	muleunit
)

add_executable (FormatTest
	FormatTest.cpp
	${CMAKE_SOURCE_DIR}/src/libs/common/Format.cpp
)

add_test (NAME FormatTest
	COMMAND FormatTest
)

target_include_directories (FormatTest
	PRIVATE ${CMAKE_SOURCE_DIR}/src
)

target_link_libraries (FormatTest
	muleunit
)

# Peer-supplied stats-tree labels (client version, OS) render untranslated and literal.
add_executable (StatTreeLabelTest
	StatTreeLabelTest.cpp
	# The CastIto* formatters CEC_StatTree_Node_Tag::GetDisplayString reaches through FormatValue.
	${CMAKE_SOURCE_DIR}/src/OtherFunctions.cpp
	# See the note on CValueMapTest below.
	${CMAKE_SOURCE_DIR}/src/LoggerConsole.cpp
)

add_test (NAME StatTreeLabelTest
	COMMAND StatTreeLabelTest
)

target_include_directories (StatTreeLabelTest
	PRIVATE ${CMAKE_BINARY_DIR}
	PRIVATE ${CMAKE_SOURCE_DIR}/src
	PRIVATE ${CMAKE_SOURCE_DIR}/src/include
	PRIVATE ${CMAKE_SOURCE_DIR}/src/libs
	PRIVATE ${CMAKE_BINARY_DIR}/src/libs
	PRIVATE ${CMAKE_BINARY_DIR}/src/libs/ec/cpp
)

target_link_libraries (StatTreeLabelTest
	muleunit
	ec
	mulecommon
)

add_executable (NetworkFunctionsTest
	NetworkFunctionsTest.cpp
	${CMAKE_SOURCE_DIR}/src/NetworkFunctions.cpp
	${CMAKE_SOURCE_DIR}/src/LibSocket.cpp
	# LibSocket.cpp includes LibSocketAsio.cpp, which resolves a Windows
	# adapter friendly name to an interface index through
	# DetectNetworkInterfaces(). That definition lives in the mulesocket
	# library this test does not link, so the translation unit has to be
	# compiled in here or the Windows link fails on the undefined symbol.
	${CMAKE_SOURCE_DIR}/src/NetworkInterfaces.cpp
	# LibSocketAsio.cpp reports an attached transport's peer, which is a
	# CNetworkAddress, so its out-of-line members have to be here too.
	${CMAKE_SOURCE_DIR}/src/NetworkAddress.cpp
)

add_test (NAME NetworkFunctionsTest
	COMMAND NetworkFunctionsTest
)

target_compile_definitions (NetworkFunctionsTest
	PRIVATE "EC_REMOTE"
)

target_include_directories (NetworkFunctionsTest
	PRIVATE ${CMAKE_SOURCE_DIR}/src
	PRIVATE ${CMAKE_SOURCE_DIR}/src/include
)

target_link_libraries (NetworkFunctionsTest
	${Boost_LIBRARIES}
)

target_link_libraries (NetworkFunctionsTest
	muleunit
	wxWidgets::NET
)

if (WIN32)
	# This test compiles LibSocket.cpp directly (not via the mulesocket
	# library), so it needs iphlpapi for GetAdaptersAddresses() itself.
	target_link_libraries (NetworkFunctionsTest iphlpapi)
endif()

add_executable (PathTest
	PathTest.cpp
	${CMAKE_SOURCE_DIR}/src/libs/common/Path.cpp
)

add_test (NAME PathTest
	COMMAND PathTest
)

target_link_libraries (PathTest
	muleunit
)

add_executable (FileFunctionsTest
	FileFunctionsTest.cpp
)

add_test (NAME FileFunctionsTest
	COMMAND FileFunctionsTest
)

# mulecommon's FileFunctions.cpp uses zlib, which the library leaves to whoever links it.
target_link_libraries (FileFunctionsTest
	muleunit
	mulecommon
	ZLIB::ZLIB
)

add_executable (RangeMapTest
	RangeMapTest.cpp
)

add_test (NAME RangeMapTest
	COMMAND RangeMapTest
)

target_include_directories (RangeMapTest
	PRIVATE ${CMAKE_SOURCE_DIR}/src
)

target_link_libraries (RangeMapTest
	muleunit
)

add_executable (StringFunctionsTest
	StringFunctionsTest.cpp
	${CMAKE_SOURCE_DIR}/src/libs/common/Path.cpp
)

add_test (NAME StringFunctionsTest
	COMMAND StringFunctionsTest
)

target_link_libraries (StringFunctionsTest
	muleunit
)

add_executable (CMuleCollectionTest
	CMuleCollectionTest.cpp
	${CMAKE_SOURCE_DIR}/src/MuleCollection.cpp
)

add_test (NAME CMuleCollectionTest
	COMMAND CMuleCollectionTest
)

target_include_directories (CMuleCollectionTest
	PRIVATE ${CMAKE_SOURCE_DIR}/src
	PRIVATE ${CMAKE_SOURCE_DIR}/src/include
)

target_link_libraries (CMuleCollectionTest
	muleunit
)

add_executable (MagnetURITest
	MagnetURITest.cpp
	${CMAKE_SOURCE_DIR}/src/MagnetURI.cpp
)

add_test (NAME MagnetURITest
	COMMAND MagnetURITest
)

target_include_directories (MagnetURITest
	PRIVATE ${CMAKE_SOURCE_DIR}/src
	PRIVATE ${CMAKE_SOURCE_DIR}/src/include
)

target_link_libraries (MagnetURITest
	muleunit
)

add_executable (ClipboardLinkSuggestionTest ClipboardLinkSuggestionTest.cpp)
add_test (NAME ClipboardLinkSuggestionTest COMMAND ClipboardLinkSuggestionTest)
target_include_directories (ClipboardLinkSuggestionTest PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries (ClipboardLinkSuggestionTest muleunit)

add_executable (SearchHistoryTest
	SearchHistoryTest.cpp
	${CMAKE_SOURCE_DIR}/src/SearchHistory.cpp
)

add_test (NAME SearchHistoryTest
	COMMAND SearchHistoryTest
)

target_include_directories (SearchHistoryTest
	PRIVATE ${CMAKE_SOURCE_DIR}/src
	PRIVATE ${CMAKE_SOURCE_DIR}/src/include
)

target_link_libraries (SearchHistoryTest
	muleunit
)

add_executable (TextFileTest
	TextFileTest.cpp
	${CMAKE_SOURCE_DIR}/src/libs/common/Path.cpp
	${CMAKE_SOURCE_DIR}/src/libs/common/TextFile.cpp
)

add_test (NAME TextFileTest
	COMMAND TextFileTest
)

target_compile_definitions (TextFileTest
	PRIVATE "SRCDIR=${CMAKE_CURRENT_SOURCE_DIR}"
)

target_include_directories (TextFileTest
	PRIVATE ${CMAKE_SOURCE_DIR}/src
	PRIVATE ${CMAKE_SOURCE_DIR}/src/include
)

target_link_libraries (TextFileTest
	muleunit
)

add_executable (ECFileConfigTest ECFileConfigTest.cpp)
add_test (NAME ECFileConfigTest COMMAND ECFileConfigTest)
target_include_directories (ECFileConfigTest PRIVATE
	${CMAKE_SOURCE_DIR}/src
	${CMAKE_SOURCE_DIR}/src/include
)
target_link_libraries (ECFileConfigTest muleunit mulecommon)

# Offline command-line coverage, including native Windows path forms.
if (Python3_Interpreter_FOUND)
	foreach (connector IN ITEMS amulecmd)
		if (TARGET ${connector})
			add_test (NAME ConnectorConfigPathTest-${connector}
				COMMAND ${Python3_EXECUTABLE}
					${CMAKE_CURRENT_SOURCE_DIR}/ConnectorConfigPathTest.py $<TARGET_FILE:${connector}>)
			# 60 s lane. Launches several offline clients.
			set_tests_properties (ConnectorConfigPathTest-${connector} PROPERTIES LABELS "slow")
		endif ()
	endforeach ()
endif ()

add_executable (OtherFunctionsTest
	OtherFunctionsTest.cpp
	${CMAKE_SOURCE_DIR}/src/OtherFunctions.cpp
)

add_test (NAME OtherFunctionsTest
	COMMAND OtherFunctionsTest
)

target_include_directories (OtherFunctionsTest
	PRIVATE ${CMAKE_BINARY_DIR}
	PRIVATE ${CMAKE_SOURCE_DIR}/src
	PRIVATE ${CMAKE_SOURCE_DIR}/src/include
)

target_link_libraries (OtherFunctionsTest
	muleunit
	mulecommon
	CRYPTOPP::CRYPTOPP
)

add_executable (LanguageListTest
	LanguageListTest.cpp
	${CMAKE_SOURCE_DIR}/src/LanguageList.cpp
	${CMAKE_SOURCE_DIR}/src/OtherFunctions.cpp
)

add_test (NAME LanguageListTest
	COMMAND LanguageListTest
)

# The list names po/ basenames, so the test needs the catalogs to check against.
target_compile_definitions (LanguageListTest
	PRIVATE "PO_SRCDIR=${CMAKE_SOURCE_DIR}/po"
)

target_include_directories (LanguageListTest
	PRIVATE ${CMAKE_BINARY_DIR}
	PRIVATE ${CMAKE_SOURCE_DIR}/src
	PRIVATE ${CMAKE_SOURCE_DIR}/src/include
)

target_link_libraries (LanguageListTest
	muleunit
	mulecommon
	CRYPTOPP::CRYPTOPP
)

add_executable (RandomFunctionsTest
	RandomFunctionsTest.cpp
	${CMAKE_SOURCE_DIR}/src/RandomFunctions.cpp
	${CMAKE_SOURCE_DIR}/src/kademlia/utils/UInt128.cpp
)

add_test (NAME RandomFunctionsTest
	COMMAND RandomFunctionsTest
)

target_include_directories (RandomFunctionsTest
	PRIVATE ${CMAKE_BINARY_DIR}
	PRIVATE ${CMAKE_SOURCE_DIR}/src
	PRIVATE ${CMAKE_SOURCE_DIR}/src/include
)

target_link_libraries (RandomFunctionsTest
	muleunit
	mulecommon
	CRYPTOPP::CRYPTOPP
	Threads::Threads
)

add_executable (UserHashTest
	UserHashTest.cpp
	${CMAKE_SOURCE_DIR}/src/UserHash.cpp
	${CMAKE_SOURCE_DIR}/src/RandomFunctions.cpp
	${CMAKE_SOURCE_DIR}/src/kademlia/utils/UInt128.cpp
)

add_test (NAME UserHashTest
	COMMAND UserHashTest
)

target_include_directories (UserHashTest
	PRIVATE ${CMAKE_BINARY_DIR}
	PRIVATE ${CMAKE_SOURCE_DIR}/src
	PRIVATE ${CMAKE_SOURCE_DIR}/src/include
)

target_link_libraries (UserHashTest
	muleunit
	mulecommon
	CRYPTOPP::CRYPTOPP
)


# libwebcommon — JWT / JSON writer / route patterns. `webcommon` PUBLIC-links
# wxWidgets::BASE and CRYPTOPP::CRYPTOPP and exposes its own headers through
# INTERFACE_INCLUDE_DIRECTORIES, so each test target only needs to depend on
# `muleunit` and `webcommon`.

add_executable (CredentialsTest
	CredentialsTest.cpp
)

add_test (NAME CredentialsTest COMMAND CredentialsTest)
# 60 s lane. Runs the production 210,000-iteration PBKDF2.
set_tests_properties (CredentialsTest PROPERTIES LABELS "slow")

target_link_libraries (CredentialsTest
	muleunit
	webcommon
)

add_executable (JwtTest
	JwtTest.cpp
)
add_test (NAME JwtTest COMMAND JwtTest)
target_link_libraries (JwtTest
	muleunit
	webcommon
	mulecommon
)

add_executable (ECCryptTest
	ECCryptTest.cpp
	${CMAKE_SOURCE_DIR}/src/libs/ec/cpp/ECCrypt.cpp
)
add_test (NAME ECCryptTest COMMAND ECCryptTest)
target_include_directories (ECCryptTest
	PRIVATE ${CMAKE_BINARY_DIR}
	PRIVATE ${CMAKE_SOURCE_DIR}/src
	PRIVATE ${CMAKE_SOURCE_DIR}/src/libs/ec/cpp
)
target_link_libraries (ECCryptTest
	muleunit
	mulecommon
	CRYPTOPP::CRYPTOPP
)

# GHSA-6qxf: a received tag's length has to match its type, and string data always ends in a
# NUL. Packets are written by hand, since CECTag cannot build a mismatched tag.
add_executable (ECTagLengthTest
	ECTagLengthTest.cpp
	# As for ECSocketFlagsTest: libec.a needs the no-op DoECLogLine / theLogger in Debug.
	${CMAKE_SOURCE_DIR}/src/LoggerConsole.cpp
)
add_test (NAME ECTagLengthTest COMMAND ECTagLengthTest)
target_include_directories (ECTagLengthTest
	PRIVATE ${CMAKE_BINARY_DIR}
	PRIVATE ${CMAKE_SOURCE_DIR}/src
	PRIVATE ${CMAKE_SOURCE_DIR}/src/include
	PRIVATE ${CMAKE_SOURCE_DIR}/src/libs
	PRIVATE ${CMAKE_BINARY_DIR}/src/libs
	PRIVATE ${CMAKE_BINARY_DIR}/src/libs/ec/cpp
)
target_link_libraries (ECTagLengthTest
	muleunit
	ec
	mulecommon
)

add_executable (SharedFilesReloadLatchTest
	SharedFilesReloadLatchTest.cpp
)
add_test (NAME SharedFilesReloadLatchTest COMMAND SharedFilesReloadLatchTest)
target_include_directories (SharedFilesReloadLatchTest
	PRIVATE ${CMAKE_BINARY_DIR}
	PRIVATE ${CMAKE_SOURCE_DIR}/src
	PRIVATE ${CMAKE_SOURCE_DIR}/src/include
)
target_link_libraries (SharedFilesReloadLatchTest
	muleunit
	mulecommon
)

add_executable (ShareExcludeTest
	ShareExcludeTest.cpp
	${CMAKE_SOURCE_DIR}/src/ShareExclude.cpp
)
add_test (NAME ShareExcludeTest COMMAND ShareExcludeTest)
target_include_directories (ShareExcludeTest
	PRIVATE ${CMAKE_BINARY_DIR}
	PRIVATE ${CMAKE_SOURCE_DIR}/src
	PRIVATE ${CMAKE_SOURCE_DIR}/src/include
)
# CDirIterator lives in mulecommon's FileFunctions.cpp, which also holds the gzip helpers.
target_link_libraries (ShareExcludeTest
	muleunit
	mulecommon
	wxWidgets::BASE
	ZLIB::ZLIB
)

# The production BMP writer must work with wx base alone and no DISPLAY.
add_executable (ChatCaptchaGeneratorTest
	ChatCaptchaGeneratorTest.cpp
	${CMAKE_SOURCE_DIR}/src/CaptchaGenerator.cpp
)
add_test (NAME ChatCaptchaGeneratorTest COMMAND ChatCaptchaGeneratorTest)
target_include_directories (ChatCaptchaGeneratorTest PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries (ChatCaptchaGeneratorTest muleunit mulecommon)

add_executable (ChatSessionStoreTest
	ChatSessionStoreTest.cpp
	${CMAKE_SOURCE_DIR}/src/ChatSessionStore.cpp
)
add_test (NAME ChatSessionStoreTest COMMAND ChatSessionStoreTest)
target_include_directories (ChatSessionStoreTest
	PRIVATE ${CMAKE_BINARY_DIR}
	PRIVATE ${CMAKE_SOURCE_DIR}/src
	PRIVATE ${CMAKE_SOURCE_DIR}/src/include
)
target_link_libraries (ChatSessionStoreTest
	muleunit
	mulecommon
)

# A wake sent while the upload throttler is busy is kept for its next wait.
add_executable (ThrottlerWakeTest ThrottlerWakeTest.cpp)
add_test (NAME ThrottlerWakeTest COMMAND ThrottlerWakeTest)
target_include_directories (ThrottlerWakeTest PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries (ThrottlerWakeTest muleunit mulecommon)

# Queue bookkeeping and the one-per-type limit for queued and running tasks.
add_executable (ThreadSchedulerTest
	ThreadSchedulerTest.cpp
	${CMAKE_SOURCE_DIR}/src/ThreadScheduler.cpp
	${CMAKE_SOURCE_DIR}/src/LoggerConsole.cpp
)
add_test (NAME ThreadSchedulerTest COMMAND ThreadSchedulerTest)
target_include_directories (ThreadSchedulerTest
	PRIVATE ${CMAKE_BINARY_DIR}
	PRIVATE ${CMAKE_SOURCE_DIR}/src
	PRIVATE ${CMAKE_SOURCE_DIR}/src/include
)
target_link_libraries (ThreadSchedulerTest
	muleunit
	mulecommon
)

# No thread wakes the main loop once it exits.
add_muleunit_test (MainLoopWakeGateTest)

# LC_CTYPE pinning stays on the calling thread.
add_muleunit_test (CCtypeAsciiScopeTest)

add_executable (SharedFileVerifyScheduleTest SharedFileVerifyScheduleTest.cpp)
add_test (NAME SharedFileVerifyScheduleTest COMMAND SharedFileVerifyScheduleTest)
target_include_directories (SharedFileVerifyScheduleTest PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries (SharedFileVerifyScheduleTest muleunit mulecommon)

add_executable (RehashDelayTest RehashDelayTest.cpp)
add_test (NAME RehashDelayTest COMMAND RehashDelayTest)
target_include_directories (RehashDelayTest PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries (RehashDelayTest muleunit mulecommon)

add_executable (MediaProbeParseTest
	MediaProbeParseTest.cpp
	${CMAKE_SOURCE_DIR}/src/MediaProbe.cpp
	${CMAKE_SOURCE_DIR}/src/AppImageEnv.cpp
)
add_test (NAME MediaProbeParseTest COMMAND MediaProbeParseTest)
target_include_directories (MediaProbeParseTest
	PRIVATE ${CMAKE_BINARY_DIR}
	PRIVATE ${CMAKE_SOURCE_DIR}/src
	PRIVATE ${CMAKE_SOURCE_DIR}/src/include
)
target_link_libraries (MediaProbeParseTest
	muleunit
	mulecommon
)

add_executable (MediaProbeEnvTest
	MediaProbeEnvTest.cpp
	${CMAKE_SOURCE_DIR}/src/MediaProbe.cpp
	${CMAKE_SOURCE_DIR}/src/AppImageEnv.cpp
)
add_test (NAME MediaProbeEnvTest COMMAND MediaProbeEnvTest)
add_executable (MediaProbeExitFixture MediaProbeExitFixture.cpp)
target_include_directories (MediaProbeExitFixture PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_include_directories (MediaProbeEnvTest
	PRIVATE ${CMAKE_BINARY_DIR}
	PRIVATE ${CMAKE_SOURCE_DIR}/src
	PRIVATE ${CMAKE_SOURCE_DIR}/src/include
)
target_link_libraries (MediaProbeEnvTest
	muleunit
	mulecommon
)

add_executable (MediaProbeDisableTest
	MediaProbeDisableTest.cpp
	${CMAKE_SOURCE_DIR}/src/MediaProbe.cpp
	${CMAKE_SOURCE_DIR}/src/AppImageEnv.cpp
)
add_test (NAME MediaProbeDisableTest COMMAND MediaProbeDisableTest)
target_include_directories (MediaProbeDisableTest PRIVATE
	${CMAKE_BINARY_DIR} ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/src/include)
target_link_libraries (MediaProbeDisableTest muleunit mulecommon)

foreach (test MediaProbeEnvTest MediaProbeDisableTest)
    add_dependencies (${test} MediaProbeExitFixture)
    target_compile_definitions (${test} PRIVATE AMULE_MEDIA_EXIT_FIXTURE="$<TARGET_FILE:MediaProbeExitFixture>")
    if (TARGET amule-media-probe)
        add_dependencies (${test} amule-media-probe)
        target_compile_definitions (${test} PRIVATE AMULE_MEDIA_HELPER_TEST="$<TARGET_FILE:amule-media-probe>")
    endif ()
endforeach ()

add_executable (JsonWriterTest
	JsonWriterTest.cpp
)
add_test (NAME JsonWriterTest COMMAND JsonWriterTest)
target_link_libraries (JsonWriterTest
	muleunit
	webcommon
	mulecommon
)

add_executable (PathPatternsTest
	PathPatternsTest.cpp
)
add_test (NAME PathPatternsTest COMMAND PathPatternsTest)
target_link_libraries (PathPatternsTest
	muleunit
	webcommon
	mulecommon
)

add_executable (EtagTest
	EtagTest.cpp
)
add_test (NAME EtagTest COMMAND EtagTest)
target_link_libraries (EtagTest
	muleunit
	webcommon
	mulecommon
)

# The SIGABRT reporting path. Forks and corrupts the heap for real, so it covers the case the
# handler exists for rather than only the easy raise(SIGABRT) one. mulecommon carries MuleDebug.
add_executable (FatalAbortBacktraceTest
	FatalAbortBacktraceTest.cpp
)
add_test (NAME FatalAbortBacktraceTest COMMAND FatalAbortBacktraceTest)
target_link_libraries (FatalAbortBacktraceTest
	muleunit
	mulecommon
)
# The build types known to carry debug info, which a backtrace needs to print a line.
target_compile_definitions (FatalAbortBacktraceTest PRIVATE
	$<$<OR:$<CONFIG:Debug>,$<CONFIG:RelWithDebInfo>>:MULE_TEST_HAS_DEBUG_INFO>
)

add_executable (StaticFsTest
	StaticFsTest.cpp
	${CMAKE_SOURCE_DIR}/src/webapi/StaticFs.cpp
)
target_include_directories (StaticFsTest
	PRIVATE ${CMAKE_SOURCE_DIR}/src/webapi
)
add_test (NAME StaticFsTest COMMAND StaticFsTest)
target_link_libraries (StaticFsTest
	muleunit
	mulecommon
)

# amuleapi shared-file content endpoint: path containment against the
# share-root list, Range parsing, and the Content-Disposition builder.
# SharedContent.cpp is plain std/POSIX (no wx, Beast or EC), same as
# StaticFs.cpp, so it links standalone here.
add_executable (SharedContentTest
	SharedContentTest.cpp
	${CMAKE_SOURCE_DIR}/src/webapi/SharedContent.cpp
)
target_include_directories (SharedContentTest
	PRIVATE ${CMAKE_SOURCE_DIR}/src/webapi
)
add_test (NAME SharedContentTest COMMAND SharedContentTest)
target_link_libraries (SharedContentTest
	muleunit
	mulecommon
)

add_executable (EventBusTest
	EventBusTest.cpp
	${CMAKE_SOURCE_DIR}/src/webapi/EventBus.cpp
)
target_include_directories (EventBusTest
	PRIVATE ${CMAKE_SOURCE_DIR}/src/webapi
)
add_test (NAME EventBusTest COMMAND EventBusTest)
target_link_libraries (EventBusTest
	muleunit
	mulecommon
)

# CEventBus's std::atomic<uint64_t> event counter needs libatomic on
# 32-bit targets without a hardware 8-byte CAS (PPC32, ARMv5/v6,
# MIPS32); same reason amuleapi links it. Empty on 64-bit.
if (LIBATOMIC)
	target_link_libraries (EventBusTest ${LIBATOMIC})
endif()

# amuleapi log tee: CRotatingLog's size cap, line stamping and the tee itself.
# The tee shares the wx-based log formatter, linked through mulecommon.
add_executable (LogTeeTest
	LogTeeTest.cpp
	${CMAKE_SOURCE_DIR}/src/webapi/LogTee.cpp
)
target_include_directories (LogTeeTest
	PRIVATE ${CMAKE_SOURCE_DIR}/src/webapi
)
add_test (NAME LogTeeTest COMMAND LogTeeTest)
target_link_libraries (LogTeeTest
	muleunit
	mulecommon
)

# Tests for EmitDiffsAndUpdate's log_appended path and cold-start
# gating. Pulls EventBus + State along with EventDiff itself — no EC,
# and the wx dependency comes from the shared JSON writers below.
add_executable (EventDiffTest
	EventDiffTest.cpp
	${CMAKE_SOURCE_DIR}/src/webapi/EventBus.cpp
	${CMAKE_SOURCE_DIR}/src/webapi/EventDiff.cpp
	# search_result_added is documented as carrying exactly a results-list
	# entry, so EventDiff emits it through the same writer the REST handler
	# uses instead of a second hand-rolled copy. That writer speaks
	# CJsonWriter, which is what brings webcommon (and wx base) in here.
	${CMAKE_SOURCE_DIR}/src/webapi/SearchJson.cpp
	${CMAKE_SOURCE_DIR}/src/webapi/SnapshotJson.cpp
	${CMAKE_SOURCE_DIR}/src/webapi/State.cpp
)
target_include_directories (EventDiffTest
	PRIVATE ${CMAKE_SOURCE_DIR}/src/webapi
	# ServerFlagNames.h reads the SRV_*FLG_* masks straight from the eD2k
	# protocol headers rather than restating them.
	PRIVATE ${CMAKE_SOURCE_DIR}/src/include
)
add_test (NAME EventDiffTest COMMAND EventDiffTest)
target_link_libraries (EventDiffTest
	muleunit
	mulecommon
	webcommon
	wxWidgets::BASE
)

# Pulls EventBus.cpp, so it needs libatomic on 32-bit targets too.
if (LIBATOMIC)
	target_link_libraries (EventDiffTest ${LIBATOMIC})
endif()

# Dashboard wire contract shared by REST and status_changed events.
add_executable (SnapshotJsonTest
	SnapshotJsonTest.cpp
	${CMAKE_SOURCE_DIR}/src/webapi/SnapshotJson.cpp
)
target_include_directories (SnapshotJsonTest PRIVATE ${CMAKE_SOURCE_DIR}/src/webapi ${CMAKE_SOURCE_DIR}/src)
add_test (NAME SnapshotJsonTest COMMAND SnapshotJsonTest)
target_link_libraries (SnapshotJsonTest muleunit webcommon wxWidgets::BASE)

# Real refresher failure/recovery and REST/SSE wire compatibility; reuses the EC fixture.
if (ENABLE_INTEGRATION_TESTS AND BUILD_AMULEAPI AND Python3_Interpreter_FOUND AND UNIX)
	add_test (NAME StatusEventsIntegrationTest
		COMMAND ${Python3_EXECUTABLE} -u ${CMAKE_CURRENT_SOURCE_DIR}/StatusEventsIntegrationTest.py
			$<TARGET_FILE:amuleapi>)
	set_tests_properties (StatusEventsIntegrationTest PROPERTIES SKIP_RETURN_CODE 77 LABELS "integration")
	add_test (NAME AmuleApiStopIntegrationTest
		COMMAND ${Python3_EXECUTABLE} -u ${CMAKE_CURRENT_SOURCE_DIR}/AmuleApiStopIntegrationTest.py
			$<TARGET_FILE:amuleapi>)
	set_tests_properties (AmuleApiStopIntegrationTest PROPERTIES SKIP_RETURN_CODE 77 LABELS "integration")
	# client_upload_ended through the real refresher and SSE, including the resume after an idle suspension.
	add_test (NAME UploadEndedIntegrationTest
		COMMAND ${Python3_EXECUTABLE} -u ${CMAKE_CURRENT_SOURCE_DIR}/UploadEndedIntegrationTest.py
			$<TARGET_FILE:amuleapi>)
	set_tests_properties (UploadEndedIntegrationTest PROPERTIES SKIP_RETURN_CODE 77 LABELS "integration" TIMEOUT 120)
	if (CMAKE_SYSTEM_NAME STREQUAL "Linux")
		add_library (ApplyGate MODULE ApplyGate.cpp)
		target_link_libraries (ApplyGate ${CMAKE_DL_LIBS})
		add_test (NAME UpdateOrderIntegrationTest
			COMMAND ${Python3_EXECUTABLE} -u ${CMAKE_CURRENT_SOURCE_DIR}/UpdateOrderIntegrationTest.py
				$<TARGET_FILE:amuleapi> $<TARGET_FILE:ApplyGate>)
		set_tests_properties (UpdateOrderIntegrationTest PROPERTIES SKIP_RETURN_CODE 77 LABELS "integration")
	endif ()
endif ()

# amuleapi-specific: tests CAmuleApiConfig's file-IO + mode-bit
# enforcement. AmuleApiConfig.cpp is statically linked into the test
# binary (rather than a webapi-side static lib) — it's a single TU and
# the amuleapi exe is the only other consumer, so an extra library
# target for one TU would just add noise.
add_executable (AmuleApiConfigTest
	AmuleApiConfigTest.cpp
	${CMAKE_SOURCE_DIR}/src/webapi/AmuleApiConfig.cpp
	${CMAKE_SOURCE_DIR}/src/webapi/AuthBypass.cpp
	${CMAKE_SOURCE_DIR}/src/webapi/ProxyAuth.cpp
)
add_test (NAME AmuleApiConfigTest COMMAND AmuleApiConfigTest)
# 60 s lane. Runs the production 210,000-iteration PBKDF2.
set_tests_properties (AmuleApiConfigTest PROPERTIES LABELS "slow")
target_include_directories (AmuleApiConfigTest
	PRIVATE ${CMAKE_SOURCE_DIR}/src/webapi
	PRIVATE ${CMAKE_SOURCE_DIR}/src
)
target_link_libraries (AmuleApiConfigTest
	muleunit
	webcommon
	mulecommon
	wxWidgets::BASE
	${Boost_LIBRARIES}
)

# amuleapi auth state — revocation set, rate limiter, header
# extraction, ISO-8601 formatter. Same vendoring pattern as the
# Config test: Auth.cpp is pulled in directly because amuleapi is
# the only other consumer.
add_executable (AuthTest
	AuthTest.cpp
	${CMAKE_SOURCE_DIR}/src/webapi/Auth.cpp
	${CMAKE_SOURCE_DIR}/src/webapi/AuthBypass.cpp
	${CMAKE_SOURCE_DIR}/src/webapi/ProxyAuth.cpp
)
add_test (NAME AuthTest COMMAND AuthTest)
target_include_directories (AuthTest
	PRIVATE ${CMAKE_SOURCE_DIR}/src/webapi
)
target_link_libraries (AuthTest
	muleunit
	webcommon
	mulecommon
	${Boost_LIBRARIES}
)

# EC password-exchange throttle: exercises the limiter at the values the
# listener ships with. The limiter lives in mulecommon, so nothing
# webapi-specific is needed here.
add_executable (RateLimiterTest
	RateLimiterTest.cpp
)
add_test (NAME RateLimiterTest COMMAND RateLimiterTest)
target_link_libraries (RateLimiterTest
	muleunit
	mulecommon
)

# amuleapi state cache — snapshot semantics + concurrent-reader
# correctness on the shared_timed_mutex.
add_executable (StateTest
	StateTest.cpp
	${CMAKE_SOURCE_DIR}/src/webapi/State.cpp
)
add_test (NAME StateTest COMMAND StateTest)
target_include_directories (StateTest
	PRIVATE ${CMAKE_SOURCE_DIR}/src/webapi
)
target_link_libraries (StateTest
	muleunit
	mulecommon
)

# amuleapi refresher — the pure EC-tag-to-State translation layer
# (Refresher.cpp) is linkable without the CamuleapiApp dependency
# tree because the orchestration body lives in RefresherTick.cpp
# (kept out of this target). Tests cover the EC_TAG_FILE_REMOVED
# delete marker, the alive-marker enqueue path, the unknown-ECID-
# no-op defence (#713-class race), and partial-update-active.
add_executable (RefresherTest
	RefresherTest.cpp
	# Refresher.cpp decodes EC_TAG_KAD_ID into a CUInt128; the class
	# lives outside libec, so the archive's ECUInt128.cpp cannot
	# resolve on its own. Mirrors amuleapi's own webapi/CMakeLists.txt.
	${CMAKE_SOURCE_DIR}/src/kademlia/utils/UInt128.cpp
	${CMAKE_SOURCE_DIR}/src/webapi/PrefsSchema.cpp
	${CMAKE_SOURCE_DIR}/src/webapi/Refresher.cpp
	${CMAKE_SOURCE_DIR}/src/webapi/State.cpp
	# OtherFunctions.cpp ships the `CastIto*` / `CastSecondsToHM`
	# formatters that `CEC_StatTree_Node_Tag::GetDisplayString` pulls
	# in via libec.a's `FormatValue`. Without this the ParseStatsTree
	# test can't link.
	${CMAKE_SOURCE_DIR}/src/OtherFunctions.cpp
	# RLE.cpp ships `PartFileEncoderData` + the stateful `RLE_Data`
	# decoder Refresher.cpp uses for `progress.parts`. Required even
	# for tests that don't directly invoke the decoder — the public
	# Apply{Update,Full} signatures take `std::map<ecid,
	# PartFileEncoderData>&` so the class is part of the link.
	${CMAKE_SOURCE_DIR}/src/RLE.cpp
	# LoggerConsole.cpp provides the no-op DoECLogLine + theLogger
	# symbols that libec.a's Debug build references unconditionally
	# (ECPacket / ECSocket / ECTag debug-print paths). Release builds
	# preprocess these calls to `do {} while(0)` via the ECLog.h
	# define, so the symbols are unused there; macOS Debug + Ubuntu
	# Debug builds link them in. Mirror amuleapi's own webapi/
	# CMakeLists.txt, which already pulls this TU in.
	${CMAKE_SOURCE_DIR}/src/LoggerConsole.cpp
)
add_test (NAME RefresherTest COMMAND RefresherTest)
target_include_directories (RefresherTest
	PRIVATE ${CMAKE_SOURCE_DIR}/src/webapi
	PRIVATE ${CMAKE_SOURCE_DIR}/src
	PRIVATE ${CMAKE_SOURCE_DIR}/src/include
	PRIVATE ${CMAKE_BINARY_DIR}
)
target_link_libraries (RefresherTest
	muleunit
	ec
	mulecommon
	mulesocket
	webcommon
	wxWidgets::NET
)

# The WebUI hard-codes its preference ranges; keep them inside amuleapi's schema.
add_executable (PrefsWebUiBoundsTest
	PrefsWebUiBoundsTest.cpp
	${CMAKE_SOURCE_DIR}/src/webapi/PrefsSchema.cpp
)
add_test (NAME PrefsWebUiBoundsTest COMMAND PrefsWebUiBoundsTest)
target_compile_definitions (PrefsWebUiBoundsTest
	PRIVATE "PREFERENCES_JS=\"${CMAKE_SOURCE_DIR}/src/webapi/static/js/views/preferences.js\""
)
target_include_directories (PrefsWebUiBoundsTest
	PRIVATE ${CMAKE_SOURCE_DIR}/src/webapi
	PRIVATE ${CMAKE_SOURCE_DIR}/src
	PRIVATE ${CMAKE_SOURCE_DIR}/src/include
	PRIVATE ${CMAKE_BINARY_DIR}
)
target_link_libraries (PrefsWebUiBoundsTest muleunit ec mulecommon)

# CompleteSourcesNeedRecompute decides whether the complete-sources throttle
# must be bypassed because the upload list went empty. #1052 added that bypass
# but guarded it on the scalar alone, leaving Hi stale (#1065), so the
# predicate now lives in a header of its own: CKnownFile reaches theApp and
# cannot be linked into a test.
# amuleapi's dotted-quad parsing and the Kad byte order EC_TAG_BOOTSTRAP_IP needs.
add_executable (Ipv4AddressTest
	Ipv4AddressTest.cpp
)

add_test (NAME Ipv4AddressTest
	COMMAND Ipv4AddressTest
)

target_include_directories (Ipv4AddressTest
	PRIVATE ${CMAKE_BINARY_DIR}
	PRIVATE ${CMAKE_SOURCE_DIR}/src
	PRIVATE ${CMAKE_SOURCE_DIR}/src/include
	PRIVATE ${CMAKE_SOURCE_DIR}/src/webapi
)

target_link_libraries (Ipv4AddressTest
	muleunit
	mulecommon
)

add_executable (JsonIntegerTest JsonIntegerTest.cpp)
add_test (NAME JsonIntegerTest COMMAND JsonIntegerTest)
target_include_directories (JsonIntegerTest PRIVATE
	${CMAKE_SOURCE_DIR}/src/webapi
	${CMAKE_SOURCE_DIR}/src/libwebcommon
)
target_link_libraries (JsonIntegerTest muleunit picojson_header)

add_executable (JsonDepthScanTest
	JsonDepthScanTest.cpp
)

add_test (NAME JsonDepthScanTest
	COMMAND JsonDepthScanTest
)

target_include_directories (JsonDepthScanTest
	PRIVATE ${CMAKE_BINARY_DIR}
	PRIVATE ${CMAKE_SOURCE_DIR}/src
	PRIVATE ${CMAKE_SOURCE_DIR}/src/include
	PRIVATE ${CMAKE_SOURCE_DIR}/src/webapi
)

target_link_libraries (JsonDepthScanTest
	muleunit
)

add_executable (CompleteSourcesThrottleTest
	CompleteSourcesThrottleTest.cpp
)

add_test (NAME CompleteSourcesThrottleTest
	COMMAND CompleteSourcesThrottleTest
)

target_include_directories (CompleteSourcesThrottleTest
	PRIVATE ${CMAKE_BINARY_DIR}
	PRIVATE ${CMAKE_SOURCE_DIR}/src
	PRIVATE ${CMAKE_SOURCE_DIR}/src/include
)

target_link_libraries (CompleteSourcesThrottleTest
	muleunit
)

# known.met encoding of a Verify Local Data result (FT_VERIFY_CORRUPT*). The codec
# lives in a header of its own: CKnownFile reaches theApp and cannot be linked
# into a test.
add_executable (VerifyLocalDataResultTest
	VerifyLocalDataResultTest.cpp
)

add_test (NAME VerifyLocalDataResultTest
	COMMAND VerifyLocalDataResultTest
)

target_include_directories (VerifyLocalDataResultTest
	PRIVATE ${CMAKE_BINARY_DIR}
	PRIVATE ${CMAKE_SOURCE_DIR}/src
	PRIVATE ${CMAKE_SOURCE_DIR}/src/include
	PRIVATE ${CMAKE_SOURCE_DIR}/src/libs
)

target_link_libraries (VerifyLocalDataResultTest
	muleunit
	mulecommon
)

# The part status written to peers (OP_FILESTATUS, OP_REASKACK). Header-only for the same
# reason as VerifyLocalDataResultTest above.
add_executable (PartStatusWriterTest
	PartStatusWriterTest.cpp
	${CMAKE_SOURCE_DIR}/src/SafeFile.cpp
	${CMAKE_SOURCE_DIR}/src/CFile.cpp
	${CMAKE_SOURCE_DIR}/src/MemFile.cpp
	${CMAKE_SOURCE_DIR}/src/kademlia/utils/UInt128.cpp
	${CMAKE_SOURCE_DIR}/src/Tag.cpp
	${CMAKE_SOURCE_DIR}/src/libs/common/Path.cpp
)

add_test (NAME PartStatusWriterTest
	COMMAND PartStatusWriterTest
)

target_include_directories (PartStatusWriterTest
	PRIVATE ${CMAKE_BINARY_DIR}
	PRIVATE ${CMAKE_SOURCE_DIR}/src
	PRIVATE ${CMAKE_SOURCE_DIR}/src/include
	PRIVATE ${CMAKE_SOURCE_DIR}/src/libs
)

target_link_libraries (PartStatusWriterTest
	muleunit
)

# The browse ("View Files") state machine. Five separate defects have been the
# same machine going wrong in a place only a peer of the right kind could reach
# -- a flat browse that completes without ever being marked finished, a peer we
# decline to contact, a terminal browse still on the pending list (#1071 and
# its follow-ups). None were reachable from a test while the logic sat on
# CUpDownClient, so it lives in a pair of its own that touches no theApp.
add_executable (BrowseLifecycleTest
	BrowseLifecycleTest.cpp
	${CMAKE_SOURCE_DIR}/src/BrowseLifecycle.cpp
)

add_test (NAME BrowseLifecycleTest
	COMMAND BrowseLifecycleTest
)

target_include_directories (BrowseLifecycleTest
	PRIVATE ${CMAKE_BINARY_DIR}
	PRIVATE ${CMAKE_SOURCE_DIR}/src
	PRIVATE ${CMAKE_SOURCE_DIR}/src/include
)

target_link_libraries (BrowseLifecycleTest
	muleunit
	mulecommon
)

# The rules about browses -- one per peer, a terminal record outliving its
# client, a disconnect after success not being a failure. They used to live on
# CBrowseManager next to the notify and the log line, which put them out of a
# test's reach; the two defects found after the lifecycle was extracted were
# both here rather than in the state machine. The store identifies peers by an
# opaque key and touches no theApp, so all of it is drivable.
add_executable (BrowseStoreTest
	BrowseStoreTest.cpp
	${CMAKE_SOURCE_DIR}/src/BrowseStore.cpp
	${CMAKE_SOURCE_DIR}/src/BrowseLifecycle.cpp
)

add_test (NAME BrowseStoreTest
	COMMAND BrowseStoreTest
)

target_include_directories (BrowseStoreTest
	PRIVATE ${CMAKE_BINARY_DIR}
	PRIVATE ${CMAKE_SOURCE_DIR}/src
	PRIVATE ${CMAKE_SOURCE_DIR}/src/include
)

target_link_libraries (BrowseStoreTest
	muleunit
	mulecommon
)

if (TARGET wxWidgets::CORE)
    # A one-file wx GUI test; it exits 77 when there is no display.
    # add_gui_test (name [LABELS labels...])
    function (add_gui_test name)
        cmake_parse_arguments (PARSE_ARGV 1 gui "" "" "LABELS")
        add_executable (${name} ${name}.cpp)
        if (WIN32)
            target_sources (${name} PRIVATE DialogLayoutTest.rc)
        endif()
        target_include_directories (${name} PRIVATE ${CMAKE_SOURCE_DIR}/src)
        target_link_libraries (${name} PRIVATE wxWidgets::CORE)
        add_test (NAME ${name} COMMAND ${name})
        set_tests_properties (${name} PROPERTIES SKIP_RETURN_CODE 77)
        if (gui_LABELS)
            set_tests_properties (${name} PROPERTIES LABELS "${gui_LABELS}")
        endif()
    endfunction()

    function (add_native_list_test name)
        add_executable (${name}
            ${name}.cpp
            NativeListTestMain.cpp
            ${CMAKE_SOURCE_DIR}/src/CellToolTipWindow.cpp
            ${CMAKE_SOURCE_DIR}/src/MuleDataViewCtrl.cpp
            ${CMAKE_SOURCE_DIR}/src/MuleVirtualDataViewCtrl.cpp
            ${CMAKE_SOURCE_DIR}/src/MuleBarRenderer.cpp
            ${CMAKE_SOURCE_DIR}/src/MuleIconTextRenderer.cpp
            ${CMAKE_SOURCE_DIR}/src/ListColumnStore.cpp
            ${CMAKE_SOURCE_DIR}/src/BarShader.cpp
            ${CMAKE_SOURCE_DIR}/src/MuleColour.cpp
            ${CMAKE_SOURCE_DIR}/src/GetTickCount.cpp
            ${ARGN}
        )
        if (WIN32)
            target_sources (${name} PRIVATE DialogLayoutTest.rc)
        endif()
        target_include_directories (${name} PRIVATE
            ${CMAKE_BINARY_DIR} ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/src/include
            ${CMAKE_SOURCE_DIR}/src/libs
        )
        target_link_libraries (${name} PRIVATE wxWidgets::CORE mulecommon)
        add_test (NAME ${name} COMMAND ${name})
        set_tests_properties (${name} PROPERTIES SKIP_RETURN_CODE 77)
    endfunction()

    add_native_list_test (RowRefreshTest)
    add_native_list_test (VirtualListRenderingTest)
    add_native_list_test (VirtualListViewportTest)
    # Settling the native GUI across the viewport scenarios takes several seconds.
    set_tests_properties (VirtualListViewportTest PROPERTIES LABELS "gui;slow")
    add_native_list_test (ColumnLayoutTest)
    add_native_list_test (ColumnFitTest
        ${CMAKE_SOURCE_DIR}/src/SearchColumnFit.cpp
        ${CMAKE_SOURCE_DIR}/src/ClientNameCellDrawing.cpp
        # DownloadStateToStr() and LabelWithColon(), for the Name cell tooltip.
        ${CMAKE_SOURCE_DIR}/src/DataToText.cpp
        ${CMAKE_SOURCE_DIR}/src/OtherFunctions.cpp
        ${CMAKE_SOURCE_DIR}/src/LoggerConsole.cpp
    )
    target_link_libraries (ColumnFitTest PRIVATE CRYPTOPP::CRYPTOPP)
endif()

# CListColumnStore maps a column id to its persistence key and default width.
# The key is the on-disk config format, so the id a caller registers has to be
# the id it looks the column up by -- a registry that renumbered stored ids
# would hand a saved width back to the wrong column, with nothing to see. Needs
# no GUI: the registry half of the class is plain wxString bookkeeping.
add_executable (ListColumnStoreTest
	ListColumnStoreTest.cpp
	${CMAKE_SOURCE_DIR}/src/ListColumnStore.cpp
)

add_test (NAME ListColumnStoreTest
	COMMAND ListColumnStoreTest
)

target_include_directories (ListColumnStoreTest
	PRIVATE ${CMAKE_BINARY_DIR}
	PRIVATE ${CMAKE_SOURCE_DIR}/src
	PRIVATE ${CMAKE_SOURCE_DIR}/src/include
)

target_link_libraries (ListColumnStoreTest
	muleunit
	mulecommon
)

# RangeFileBody is the Boost.Beast Body amuleapi serves shared content with: a
# bounded [first, last] window read through a fixed 64 KiB buffer. Header-only
# and free of wx and of the rest of the webapi tree, so the test compiles on
# its own -- it only needs the Boost headers amuleapi already builds against.
add_executable (RangeFileBodyTest
	RangeFileBodyTest.cpp
)

add_test (NAME RangeFileBodyTest
	COMMAND RangeFileBodyTest
)

target_include_directories (RangeFileBodyTest
	PRIVATE ${CMAKE_SOURCE_DIR}/src/webapi
)

target_link_libraries (RangeFileBodyTest
	muleunit
	mulecommon
	${Boost_LIBRARIES}
)

# CHttpServer::Stop with an SSE handler blocked on a peer that stopped reading.
# Gated like amuleapi: HttpServer.cpp needs the zlib that BUILD_AMULEAPI brings.
if (BUILD_AMULEAPI)
	add_executable (HttpServerStopTest
		HttpServerStopTest.cpp
		${CMAKE_SOURCE_DIR}/src/webapi/HttpServer.cpp
	)
	add_test (NAME HttpServerStopTest COMMAND HttpServerStopTest)
	# Check the actual console stream as well as the response assertions in
	# HandlerErrorsDoNotDiscloseRequestData.
	set_tests_properties (HttpServerStopTest PROPERTIES FAIL_REGULAR_EXPRESSION "fixture-private-marker;fixture_private_marker_")
	target_include_directories (HttpServerStopTest
		PRIVATE ${CMAKE_SOURCE_DIR}/src
		PRIVATE ${CMAKE_SOURCE_DIR}/src/webapi
	)
	target_link_libraries (HttpServerStopTest
		muleunit
		mulecommon
		webcommon
		ZLIB::ZLIB
		${Boost_LIBRARIES}
	)
endif ()

# The two part-index predicates behind `next_requested_part_index` /
# `downloading_part_index` on the per-file client rows. Every branch that
# matters turns on a value a live peer will not produce on request -- the
# 0xffff sentinel, the boundary at part_count, a file with more than 65535
# parts, a source whose state flips to "downloading" -- so PartIndex.h is
# header-only and free of wx, Beast and EC, and the test needs nothing but
# the harness.
# The chunk-bar palette and the two legends the row context menu opens.
# Header-only and wx-free on purpose (see PartBarLegend.h): the colours, the rows
# of each legend and which legend a column gets are all decided without a
# toolkit, so a headless run can check the half of the feature that can drift
# silently. Needs no app and no daemon.
#
# This comment described a "?" beside the column headers until now. That
# affordance never shipped: #1218 replaced it with a row context-menu entry
# because the header hit test could not work -- clickX and GetColumnLeft() are
# not in the same coordinate space -- and header clicks only sort. The test it
# claimed to cover went with it.
# Where each part sits in a chunk bar, and which of the two unrelated things the
# shared-files bar draws. Header-only and wx-free (see PartBarSpans.h): the
# geometry and the mode choice come from two integers, so a headless run can
# check the arithmetic that was silently wrong. Needs no app and no daemon.
add_executable (PartBarSpansTest
	PartBarSpansTest.cpp
)

add_test (NAME PartBarSpansTest
	COMMAND PartBarSpansTest
)

target_include_directories (PartBarSpansTest
	PRIVATE ${CMAKE_SOURCE_DIR}/src
)

target_link_libraries (PartBarSpansTest
	muleunit
)

add_executable (PartBarLegendTest
	PartBarLegendTest.cpp
)

add_test (NAME PartBarLegendTest
	COMMAND PartBarLegendTest
)

# The one thing in this suite that is not header-only: the availability fade is
# duplicated in the Web UI, which has no build step to generate one side from the
# other, so the test reads the browser's own sources and compares. Same SRCDIR
# trick as TextFileTest.
target_compile_definitions (PartBarLegendTest
	PRIVATE "SRCDIR=${CMAKE_CURRENT_SOURCE_DIR}"
)

target_include_directories (PartBarLegendTest
	PRIVATE ${CMAKE_SOURCE_DIR}/src
)

target_link_libraries (PartBarLegendTest
	muleunit
)

# eMuleAI vendor capability bits (CT_MOD_MISCOPTIONS) and the "ip6"/"bi6" hex
# address encoding. Both are wire format shared with another implementation and
# both fail silently when wrong -- a misplaced bit makes aMule advertise a
# transport it does not have. CUpDownClient reaches theApp, so the model lives
# in a header of its own and is tested there.
add_executable (PeerCapabilitiesTest
	PeerCapabilitiesTest.cpp
	# The unknown-vendor-tag test reads a tag stream through the same classes
	# the handshake does, because the property it pins -- an unknown tag
	# consumes its own bytes -- is a wire property and not a client one. Same
	# TU set as CTagTest.
	${CMAKE_SOURCE_DIR}/src/SafeFile.cpp
	${CMAKE_SOURCE_DIR}/src/MemFile.cpp
	${CMAKE_SOURCE_DIR}/src/Tag.cpp
)

add_test (NAME PeerCapabilitiesTest
	COMMAND PeerCapabilitiesTest
)

target_include_directories (PeerCapabilitiesTest
	PRIVATE ${CMAKE_BINARY_DIR}
	PRIVATE ${CMAKE_SOURCE_DIR}/src
	PRIVATE ${CMAKE_SOURCE_DIR}/src/include
)

target_link_libraries (PeerCapabilitiesTest
	muleunit
)

# CT_MOD_YOUR_IP corroboration: that a claim for an address this machine does
# not hold is never believed however many peers repeat it, and, among the
# addresses it does hold, how many unrelated peers have to agree, what
# "unrelated" is keyed on, and how long a voice keeps counting. eMuleAI
# believes the first peer that answers; this follows emule-qt and does not.
# Header-only for the same reason as PeerCapabilities: CUpDownClient reaches
# theApp.
add_executable (PublicIPv6CorroborationTest
	PublicIPv6CorroborationTest.cpp
)

add_test (NAME PublicIPv6CorroborationTest
	COMMAND PublicIPv6CorroborationTest
)

target_include_directories (PublicIPv6CorroborationTest
	PRIVATE ${CMAKE_BINARY_DIR}
	PRIVATE ${CMAKE_SOURCE_DIR}/src
	PRIVATE ${CMAKE_SOURCE_DIR}/src/include
)

target_link_libraries (PublicIPv6CorroborationTest
	muleunit
	mulecommon
)

# OP_PUBLICIP_ANSWER (0x98) quorum: one peer, or one /16, never sets our IPv4.
add_executable (PublicIPAnswerPolicyTest PublicIPAnswerPolicyTest.cpp)
add_test (NAME PublicIPAnswerPolicyTest COMMAND PublicIPAnswerPolicyTest)
target_include_directories (PublicIPAnswerPolicyTest
	PRIVATE ${CMAKE_BINARY_DIR}
	PRIVATE ${CMAKE_SOURCE_DIR}/src
	PRIVATE ${CMAKE_SOURCE_DIR}/src/include
)
target_link_libraries (PublicIPAnswerPolicyTest muleunit mulecommon)

# OP_UDPRESERVEDPROT2 frame demultiplexing: the type byte, the payload window
# handed to each handler, the unknown-type drop, and the log throttle that
# keeps an unknown-frame flood from becoming a log flood. Same reason for the
# separate header: CClientUDPSocket needs theApp.
add_executable (ReservedProtocolFramesTest
	ReservedProtocolFramesTest.cpp
)

add_test (NAME ReservedProtocolFramesTest
	COMMAND ReservedProtocolFramesTest
)

target_include_directories (ReservedProtocolFramesTest
	PRIVATE ${CMAKE_BINARY_DIR}
	PRIVATE ${CMAKE_SOURCE_DIR}/src
	PRIVATE ${CMAKE_SOURCE_DIR}/src/include
)

target_link_libraries (ReservedProtocolFramesTest
	muleunit
	mulecommon
)

add_executable (PartIndexTest
	PartIndexTest.cpp
)

add_test (NAME PartIndexTest
	COMMAND PartIndexTest
)

target_include_directories (PartIndexTest
	PRIVATE ${CMAKE_SOURCE_DIR}/src/webapi
)

target_link_libraries (PartIndexTest
	muleunit
)

add_executable (Ed2kFileLinkTest
	Ed2kFileLinkTest.cpp
)

add_test (NAME Ed2kFileLinkTest
	COMMAND Ed2kFileLinkTest
)

target_include_directories (Ed2kFileLinkTest
	PRIVATE ${CMAKE_SOURCE_DIR}/src/webapi
)

target_link_libraries (Ed2kFileLinkTest
	muleunit
)

# EC_TAG_CLIENT_MOD_CAPABILITIES: the headless view of a peer's negotiated
# vendor capabilities. The Client Details dialog that renders the same data
# lives in amule/amulegui and needs an X server, so this tag is what makes that
# display observable in CI -- and its encoding is pinned here rather than in a
# GUI nobody can open. Same TU set and the same LoggerConsole.cpp reason as
# ECIdDiffTest.
add_executable (ECClientCapabilitiesTest
	ECClientCapabilitiesTest.cpp
	${CMAKE_SOURCE_DIR}/src/LoggerConsole.cpp
)

add_test (NAME ECClientCapabilitiesTest
	COMMAND ECClientCapabilitiesTest
)

target_include_directories (ECClientCapabilitiesTest
	PRIVATE ${CMAKE_BINARY_DIR}
	PRIVATE ${CMAKE_SOURCE_DIR}/src
	PRIVATE ${CMAKE_SOURCE_DIR}/src/include
	PRIVATE ${CMAKE_SOURCE_DIR}/src/libs
	PRIVATE ${CMAKE_BINARY_DIR}/src/libs
	PRIVATE ${CMAKE_BINARY_DIR}/src/libs/ec/cpp
)

target_link_libraries (ECClientCapabilitiesTest
	muleunit
	ec
	mulecommon
)

# Media filter round trip through the real EC search-request constructor.
add_executable (SearchMetadataTest
	SearchMetadataTest.cpp
	${CMAKE_SOURCE_DIR}/src/OtherFunctions.cpp
	${CMAKE_SOURCE_DIR}/src/kademlia/utils/UInt128.cpp
	${CMAKE_SOURCE_DIR}/src/LoggerConsole.cpp
)
add_test (NAME SearchMetadataTest COMMAND SearchMetadataTest)
target_include_directories (SearchMetadataTest PRIVATE
	${CMAKE_BINARY_DIR}
	${CMAKE_SOURCE_DIR}/src
	${CMAKE_SOURCE_DIR}/src/include
	${CMAKE_SOURCE_DIR}/src/libs
	${CMAKE_BINARY_DIR}/src/libs
	${CMAKE_BINARY_DIR}/src/libs/ec/cpp
)
target_link_libraries (SearchMetadataTest muleunit ec mulecommon mulesocket)

# Recorded desktop forms: exact numeric conversion and EC compatibility.
add_executable (SearchFormTest
	SearchFormTest.cpp
	${CMAKE_SOURCE_DIR}/src/LoggerConsole.cpp
)
add_test (NAME SearchFormTest COMMAND SearchFormTest)
target_include_directories (SearchFormTest PRIVATE
	${CMAKE_BINARY_DIR} ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/src/include
	${CMAKE_SOURCE_DIR}/src/libs ${CMAKE_BINARY_DIR}/src/libs
	${CMAKE_BINARY_DIR}/src/libs/ec/cpp)
target_link_libraries (SearchFormTest muleunit ec mulecommon)

# Duplicate-search identity and lifecycle eligibility, without a GUI or network.
add_executable (SearchRequestTest SearchRequestTest.cpp)
add_test (NAME SearchRequestTest COMMAND SearchRequestTest)
target_include_directories (SearchRequestTest PRIVATE
	${CMAKE_BINARY_DIR}
	${CMAKE_SOURCE_DIR}/src
	${CMAKE_SOURCE_DIR}/src/include
)
target_link_libraries (SearchRequestTest muleunit mulecommon)

# Source estimates must be independent of network arrival order and filename grouping.
add_executable (SearchSourceCountTest SearchSourceCountTest.cpp)
add_test (NAME SearchSourceCountTest COMMAND SearchSourceCountTest)
target_include_directories (SearchSourceCountTest PRIVATE
	${CMAKE_SOURCE_DIR}/src
	${CMAKE_SOURCE_DIR}/src/libs
)
target_link_libraries (SearchSourceCountTest muleunit mulecommon)

# AllSearch type (issue #1542): enum/EC alignment and CSearchRequest reuse logic.
add_executable (AllSearchTypeTest AllSearchTypeTest.cpp)
add_test (NAME AllSearchTypeTest COMMAND AllSearchTypeTest)
target_include_directories (AllSearchTypeTest PRIVATE
	${CMAKE_BINARY_DIR}
	${CMAKE_SOURCE_DIR}/src
	${CMAKE_SOURCE_DIR}/src/include
	${CMAKE_SOURCE_DIR}/src/libs
	${CMAKE_BINARY_DIR}/src/libs
	${CMAKE_BINARY_DIR}/src/libs/ec/cpp
)
target_link_libraries (AllSearchTypeTest muleunit mulecommon ec)

# Where amule/amuled look for amuleapi before falling back to PATH.
# Only http and https URLs reach the downloader.
add_executable (HttpUrlTest HttpUrlTest.cpp)
add_test (NAME HttpUrlTest COMMAND HttpUrlTest)
target_include_directories (HttpUrlTest PRIVATE
	${CMAKE_BINARY_DIR}
	${CMAKE_SOURCE_DIR}/src
	${CMAKE_SOURCE_DIR}/src/include
)
target_link_libraries (HttpUrlTest muleunit mulecommon wxWidgets::BASE)

add_executable (HelperBinaryPathTest HelperBinaryPathTest.cpp)
add_test (NAME HelperBinaryPathTest COMMAND HelperBinaryPathTest)
target_include_directories (HelperBinaryPathTest PRIVATE
	${CMAKE_BINARY_DIR}
	${CMAKE_SOURCE_DIR}/src
	${CMAKE_SOURCE_DIR}/src/include
)
target_link_libraries (HelperBinaryPathTest muleunit mulecommon wxWidgets::BASE)

# Linux only: the Windows and macOS autostart backends write the user's own registry and
# LaunchAgents; the XDG one follows $XDG_CONFIG_HOME into a scratch directory.
if (UNIX AND NOT APPLE)
	# Unix execvp lookup and the shared Flatpak/host config environment rules.
	add_executable (PlayerExecutableTest PlayerExecutableTest.cpp)
	add_test (NAME PlayerExecutableTest COMMAND PlayerExecutableTest)
	target_include_directories (PlayerExecutableTest PRIVATE ${CMAKE_SOURCE_DIR}/src)
	target_link_libraries (PlayerExecutableTest muleunit mulecommon wxWidgets::BASE)

	add_executable (AutostartManagerTest
		AutostartManagerTest.cpp
		${CMAKE_SOURCE_DIR}/src/AutostartManager.cpp
	)
	add_test (NAME AutostartManagerTest COMMAND AutostartManagerTest)
	target_include_directories (AutostartManagerTest PRIVATE
		${CMAKE_BINARY_DIR}
		${CMAKE_SOURCE_DIR}/src
		${CMAKE_SOURCE_DIR}/src/include
	)
	target_link_libraries (AutostartManagerTest muleunit mulecommon)
endif()

# Integration tests use isolated configs, no public servers or Kad peers. Time limits live in
# CI, not in TIMEOUT properties, which would also cap distro builds that run ctest with no limit.
option (ENABLE_INTEGRATION_TESTS
	"Register tests that run real aMule programs on loopback. Timing-sensitive, so off for package builds"
	OFF)
# Exercise the production sleep entry points against an isolated session bus, with wall-clock bounds.
if (ENABLE_INTEGRATION_TESTS AND CMAKE_SYSTEM_NAME STREQUAL "Linux" AND GLIB_FOUND)
	add_executable (SleepInhibitionTest
		SleepInhibitionTest.cpp
		${CMAKE_SOURCE_DIR}/src/CFile.cpp
		${CMAKE_SOURCE_DIR}/src/SafeFile.cpp
		${CMAKE_SOURCE_DIR}/src/Tag.cpp
		${CMAKE_SOURCE_DIR}/src/kademlia/utils/UInt128.cpp
		${CMAKE_SOURCE_DIR}/src/PlatformSpecific.cpp
		${CMAKE_SOURCE_DIR}/src/Logger.cpp
	)
	target_compile_definitions (SleepInhibitionTest PRIVATE HAVE_GIO AMULE_DAEMON wxUSE_GUI=0 AMULE_SLEEP_INHIBITION_TEST)
	target_include_directories (SleepInhibitionTest PRIVATE
		${CMAKE_BINARY_DIR} ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/src/include
		${CMAKE_SOURCE_DIR}/src/libs ${CMAKE_BINARY_DIR}/src/libs
		${CMAKE_BINARY_DIR}/src/libs/ec/cpp ${GLIB_INCLUDE_DIRS}
	)
	target_link_libraries (SleepInhibitionTest PRIVATE mulecommon wxWidgets::BASE ${GLIB_LIBRARIES})
	add_test (NAME SleepInhibitionTest COMMAND SleepInhibitionTest)
	add_test (NAME SleepInhibitionNoBusTest COMMAND SleepInhibitionTest --no-bus)
	add_test (NAME SleepInhibitionBusRestartTest COMMAND SleepInhibitionTest --restart-bus)
	set_tests_properties (SleepInhibitionTest SleepInhibitionNoBusTest SleepInhibitionBusRestartTest PROPERTIES
		SKIP_RETURN_CODE 77 LABELS "integration")
	if (Python3_Interpreter_FOUND AND TARGET amuled)
		add_test (NAME SleepModeDaemonIntegrationTest
			COMMAND SleepInhibitionTest --daemon ${Python3_EXECUTABLE}
				${CMAKE_CURRENT_SOURCE_DIR}/SleepModeDaemonIntegrationTest.py $<TARGET_FILE:amuled>)
		set_tests_properties (SleepModeDaemonIntegrationTest PROPERTIES
			SKIP_RETURN_CODE 77 LABELS "integration" TIMEOUT 120)
	endif ()
endif ()
if (ENABLE_INTEGRATION_TESTS AND BUILD_DAEMON AND Python3_Interpreter_FOUND)
	add_test (NAME UnicodeCommandLineIntegrationTest
		COMMAND ${Python3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/UnicodeCommandLineIntegrationTest.py $<TARGET_FILE:amuled>
	)
	# 60 s lane. Launches three daemons, each with a 15 s watchdog.
	set_tests_properties (UnicodeCommandLineIntegrationTest PROPERTIES LABELS "slow")
endif ()
# Linux only: the fake gateway joins multicast groups by interface index.
if (ENABLE_INTEGRATION_TESTS AND ENABLE_UPNP AND Python3_Interpreter_FOUND AND UNIX AND NOT APPLE)
	add_executable (UPnPPortMappingDriver
		UPnPPortMappingDriver.cpp
		${CMAKE_SOURCE_DIR}/src/UPnPBase.cpp
	)
	# Not muleunit: this has its own main. MULEUNIT drops the logging calls into the core logger.
	target_compile_definitions (UPnPPortMappingDriver PRIVATE MULEUNIT wxUSE_GUI=0)
	target_include_directories (UPnPPortMappingDriver PRIVATE
		${CMAKE_BINARY_DIR}
		${CMAKE_SOURCE_DIR}/src
		${CMAKE_SOURCE_DIR}/src/include
		${CMAKE_SOURCE_DIR}/src/libs
	)
	target_link_libraries (UPnPPortMappingDriver mulecommon wxWidgets::BASE UPNP::Shared ${Boost_LIBRARIES})
	set (UPNP_TEST_BINARIES $<TARGET_FILE:UPnPPortMappingDriver>)
	if (BUILD_DAEMON)
		list (APPEND UPNP_TEST_BINARIES $<TARGET_FILE:amuled>)
	endif ()
	add_test (NAME UPnPPortMappingIntegrationTest
		COMMAND ${Python3_EXECUTABLE} -u
			${CMAKE_CURRENT_SOURCE_DIR}/UPnPPortMappingIntegrationTest.py
			${UPNP_TEST_BINARIES}
	)
	set_tests_properties (UPnPPortMappingIntegrationTest PROPERTIES
		SKIP_RETURN_CODE 77 LABELS "integration")
endif ()
if (ENABLE_INTEGRATION_TESTS AND BUILD_DAEMON AND UNIX AND NOT APPLE)
	if (Python3_Interpreter_FOUND)
		# Runs a test in a network of its own, with a private and a public IPv4. Empty where the host
		# does not allow that. A test whose daemon punches this host's private IPv4 needs it: the
		# punch also sweeps the 16 ports on each side, where another test's sockets may be.
		set (own_network ${CMAKE_CURRENT_SOURCE_DIR}/own_network.sh)
		execute_process (COMMAND ${own_network} true
			RESULT_VARIABLE own_network_result OUTPUT_QUIET ERROR_QUIET)
		if (NOT own_network_result EQUAL 0)
			message (STATUS "No unprivileged network namespaces: the NAT-T tests run one at a time, "
				"and those that need a public address not at all")
			set (own_network)
		endif ()
		add_test (NAME KadDistributionECTest COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/KadDistributionECTest.py $<TARGET_FILE:amuled>)
		set_tests_properties (KadDistributionECTest PROPERTIES LABELS "integration")
		add_test (NAME ECAeadTagTypeIntegrationTest
			COMMAND ${Python3_EXECUTABLE}
				${CMAKE_CURRENT_SOURCE_DIR}/ECAeadTagTypeIntegrationTest.py $<TARGET_FILE:amuled>
		)
		set_tests_properties (ECAeadTagTypeIntegrationTest PROPERTIES LABELS "integration")
		target_compile_definitions (amuled PRIVATE AMULE_API_RESTART_TEST_HOOK)
		add_test (NAME AmuleApiRestartIntegrationTest
			COMMAND ${Python3_EXECUTABLE}
				${CMAKE_CURRENT_SOURCE_DIR}/AmuleApiRestartIntegrationTest.py $<TARGET_FILE:amuled>
		)
		set_tests_properties (AmuleApiRestartIntegrationTest PROPERTIES LABELS "integration")
		if (BUILD_AMULEAPI)
			add_test (NAME AmuleApiPortRetryIntegrationTest
				COMMAND ${Python3_EXECUTABLE}
					${CMAKE_CURRENT_SOURCE_DIR}/AmuleApiPortRetryIntegrationTest.py
					$<TARGET_FILE:amuled> $<TARGET_FILE:amuleapi>
			)
			set_tests_properties (AmuleApiPortRetryIntegrationTest PROPERTIES LABELS "integration")
		endif ()
		if (CMAKE_SYSTEM_NAME STREQUAL "Linux")
			add_library (UploadReadDelay MODULE UploadReadDelay.cpp)
			target_link_libraries (UploadReadDelay ${CMAKE_DL_LIBS} ZLIB::ZLIB)
			foreach (diagnostic_stage diagnostics diagnostics-off)
				add_test (NAME UploadRead-${diagnostic_stage}
					COMMAND ${Python3_EXECUTABLE} -u
						${CMAKE_CURRENT_SOURCE_DIR}/UploadStoragePoolIntegrationTest.py
						$<TARGET_FILE:amuled> $<TARGET_FILE:UploadReadDelay> --stage ${diagnostic_stage})
				set_tests_properties (UploadRead-${diagnostic_stage} PROPERTIES TIMEOUT 120 LABELS "integration")
			endforeach ()
			# 127.x.y.0 is local only on Linux.
			add_library (FakePeerConnect MODULE FakePeerConnect.cpp)
			target_link_libraries (FakePeerConnect ${CMAKE_DL_LIBS})
			add_test (NAME DotZeroPeerIntegrationTest
				COMMAND ${Python3_EXECUTABLE} -u
					${CMAKE_CURRENT_SOURCE_DIR}/DotZeroPeerIntegrationTest.py
					$<TARGET_FILE:amuled> $<TARGET_FILE:FakePeerConnect>)
			set_tests_properties (DotZeroPeerIntegrationTest PROPERTIES LABELS "integration")
			add_test (NAME HelloAnswerIdChangeIntegrationTest
				COMMAND ${Python3_EXECUTABLE} -u
					${CMAKE_CURRENT_SOURCE_DIR}/HelloAnswerIdChangeIntegrationTest.py
					$<TARGET_FILE:amuled> $<TARGET_FILE:FakePeerConnect>)
			set_tests_properties (HelloAnswerIdChangeIntegrationTest PROPERTIES LABELS "integration")
			add_test (NAME DisplayRatesIntegrationTest
				COMMAND ${Python3_EXECUTABLE} -u
					${CMAKE_CURRENT_SOURCE_DIR}/DisplayRatesIntegrationTest.py $<TARGET_FILE:amuled>
			)
			set_tests_properties (DisplayRatesIntegrationTest PROPERTIES TIMEOUT 90 LABELS "integration")
			add_test (NAME DownloadDisplayRatesIntegrationTest
				COMMAND ${Python3_EXECUTABLE} -u
					${CMAKE_CURRENT_SOURCE_DIR}/DownloadDisplayRatesIntegrationTest.py $<TARGET_FILE:amuled>
			)
			set_tests_properties (DownloadDisplayRatesIntegrationTest PROPERTIES LABELS "integration")
			add_test (NAME DownloadLimitHelloIntegrationTest
				COMMAND ${Python3_EXECUTABLE} -u
					${CMAKE_CURRENT_SOURCE_DIR}/DownloadLimitHelloIntegrationTest.py $<TARGET_FILE:amuled>
			)
			set_tests_properties (DownloadLimitHelloIntegrationTest PROPERTIES LABELS "integration")
			add_test (NAME ShortBlockPacketIntegrationTest
				COMMAND ${Python3_EXECUTABLE} -u
					${CMAKE_CURRENT_SOURCE_DIR}/ShortBlockPacketIntegrationTest.py $<TARGET_FILE:amuled>
			)
			# Starts 20 authenticated daemon profiles; use the process integration budget.
			set_tests_properties (ShortBlockPacketIntegrationTest PROPERTIES LABELS "integration")
			add_test (NAME TinyBlockPacketIntegrationTest
				COMMAND ${Python3_EXECUTABLE} -u
					${CMAKE_CURRENT_SOURCE_DIR}/TinyBlockPacketIntegrationTest.py $<TARGET_FILE:amuled>
			)
			# CPU-bound and timed: parallel tests stretched it past its deadline.
			set_tests_properties (TinyBlockPacketIntegrationTest
				PROPERTIES LABELS "integration" RUN_SERIAL TRUE)
			add_test (NAME CallbackCooldownIntegrationTest
				COMMAND ${Python3_EXECUTABLE} -u
					${CMAKE_CURRENT_SOURCE_DIR}/CallbackCooldownIntegrationTest.py $<TARGET_FILE:amuled>
			)
			add_test (NAME UploadRefillIntegrationTest
				COMMAND ${Python3_EXECUTABLE} -u
					${CMAKE_CURRENT_SOURCE_DIR}/UploadRefillIntegrationTest.py
					$<TARGET_FILE:amuled> --seconds 3
					--storage-delay-fixture $<TARGET_FILE:UploadReadDelay>
			)
			set_tests_properties (UploadRefillIntegrationTest PROPERTIES LABELS "integration")
			if (NOT MMAP_SUPPORTED)
				set_tests_properties (UploadRefillIntegrationTest PROPERTIES
					ENVIRONMENT "AMULE_TEST_SKIP_MMAP=1")
			endif()
			add_test (NAME UploadRefillCompressedIntegrationTest
				COMMAND ${Python3_EXECUTABLE} -u
					${CMAKE_CURRENT_SOURCE_DIR}/UploadRefillIntegrationTest.py
					$<TARGET_FILE:amuled> --seconds 3 --compress
			)
			set_tests_properties (UploadRefillCompressedIntegrationTest PROPERTIES LABELS "integration")
			add_test (NAME UploadThrottlerWakeIntegrationTest
				COMMAND ${Python3_EXECUTABLE} -u
					${CMAKE_CURRENT_SOURCE_DIR}/UploadThrottlerWakeIntegrationTest.py $<TARGET_FILE:amuled>
			)
			set_tests_properties (UploadThrottlerWakeIntegrationTest PROPERTIES LABELS "integration")
			add_test (NAME UploadDrainTimeoutIntegrationTest
				COMMAND ${Python3_EXECUTABLE} -u
					${CMAKE_CURRENT_SOURCE_DIR}/UploadDrainTimeoutIntegrationTest.py $<TARGET_FILE:amuled>
			)
			set_tests_properties (UploadDrainTimeoutIntegrationTest PROPERTIES LABELS "integration")
			add_test (NAME UploadSlotLogStateIntegrationTest
				COMMAND ${Python3_EXECUTABLE} -u
					${CMAKE_CURRENT_SOURCE_DIR}/UploadSlotLogStateIntegrationTest.py $<TARGET_FILE:amuled>
			)
			set_tests_properties (UploadSlotLogStateIntegrationTest PROPERTIES LABELS "integration")
			add_test (NAME ClientBanLifetimeIntegrationTest
				COMMAND ${Python3_EXECUTABLE} -u
					${CMAKE_CURRENT_SOURCE_DIR}/ClientBanLifetimeIntegrationTest.py $<TARGET_FILE:amuled>
			)
			set_tests_properties (ClientBanLifetimeIntegrationTest PROPERTIES LABELS "integration")
			# Two loopback peer addresses (127.0.0.2, 127.0.0.3) need Linux.
			add_test (NAME UploadSlotScopeIntegrationTest
				COMMAND ${Python3_EXECUTABLE} -u
					${CMAKE_CURRENT_SOURCE_DIR}/UploadSlotScopeIntegrationTest.py $<TARGET_FILE:amuled>
			)
			set_tests_properties (UploadSlotScopeIntegrationTest PROPERTIES LABELS "integration")
			add_test (NAME UploadQueueReaskIntegrationTest
				COMMAND ${Python3_EXECUTABLE} -u
					${CMAKE_CURRENT_SOURCE_DIR}/UploadQueueReaskIntegrationTest.py $<TARGET_FILE:amuled>
			)
			set_tests_properties (UploadQueueReaskIntegrationTest PROPERTIES LABELS "integration")
			if (ENABLE_IPV6)
				foreach (peer_id IN ITEMS lowid highid)
					add_test (NAME UploadQueueIPv6IntegrationTest-${peer_id}
						COMMAND ${Python3_EXECUTABLE} -u
							${CMAKE_CURRENT_SOURCE_DIR}/UploadQueueIPv6IntegrationTest.py
							$<TARGET_FILE:amuled> ${peer_id}
					)
					set_tests_properties (UploadQueueIPv6IntegrationTest-${peer_id}
						PROPERTIES LABELS "integration")
				endforeach ()
			endif ()
		endif()
		add_test (NAME HashsetAnswerIntegrationTest
			COMMAND ${Python3_EXECUTABLE} -u
				${CMAKE_CURRENT_SOURCE_DIR}/HashsetAnswerIntegrationTest.py $<TARGET_FILE:amuled>
		)
		set_tests_properties (HashsetAnswerIntegrationTest PROPERTIES LABELS "integration")
		add_test (NAME ShareExcludeDefaultsIntegrationTest
			COMMAND ${Python3_EXECUTABLE}
				${CMAKE_CURRENT_SOURCE_DIR}/ShareExcludeDefaultsIntegrationTest.py $<TARGET_FILE:amuled>
		)
		set_tests_properties (ShareExcludeDefaultsIntegrationTest PROPERTIES LABELS "integration")
		add_test (NAME PathDefaultsIntegrationTest
			COMMAND ${Python3_EXECUTABLE}
				${CMAKE_CURRENT_SOURCE_DIR}/PathDefaultsIntegrationTest.py $<TARGET_FILE:amuled>
		)
		set_tests_properties (PathDefaultsIntegrationTest PROPERTIES LABELS "integration")
		set (logging_format_command ${Python3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/LoggingFormatIntegrationTest.py $<TARGET_FILE:amuled>)
		if (BUILD_AMULECMD)
			list (APPEND logging_format_command --amulecmd $<TARGET_FILE:amulecmd>)
		endif ()
		add_test (NAME LoggingFormatIntegrationTest COMMAND ${logging_format_command})
		set_tests_properties (LoggingFormatIntegrationTest PROPERTIES LABELS "integration")
		add_test (NAME LoggerRuntimeIntegrationTest
			COMMAND ${Python3_EXECUTABLE}
				${CMAKE_CURRENT_SOURCE_DIR}/LoggerRuntimeIntegrationTest.py $<TARGET_FILE:amuled>
		)
		set_tests_properties (LoggerRuntimeIntegrationTest PROPERTIES LABELS "integration")
		add_test (NAME LogfilePathIntegrationTest
			COMMAND ${Python3_EXECUTABLE}
				${CMAKE_CURRENT_SOURCE_DIR}/LogfilePathIntegrationTest.py $<TARGET_FILE:amuled>
		)
		set_tests_properties (LogfilePathIntegrationTest PROPERTIES LABELS "integration")
		add_test (NAME PublishMetrics-kad2
			COMMAND ${Python3_EXECUTABLE}
				${CMAKE_CURRENT_SOURCE_DIR}/PublishMetricsIntegrationTest.py $<TARGET_FILE:amuled>
		)
		set_tests_properties (PublishMetrics-kad2 PROPERTIES LABELS "integration" SKIP_RETURN_CODE 77)
		add_test (NAME KadIndexLifecycleECTest
			COMMAND ${Python3_EXECUTABLE}
				${CMAKE_CURRENT_SOURCE_DIR}/KadIndexLifecycleECTest.py $<TARGET_FILE:amuled>
		)
		set_tests_properties (KadIndexLifecycleECTest PROPERTIES LABELS "integration")
		add_test (NAME AllSearchIntegrationTest
			COMMAND ${Python3_EXECUTABLE}
				${CMAKE_CURRENT_SOURCE_DIR}/AllSearchIntegrationTest.py $<TARGET_FILE:amuled>
		)
		set_tests_properties (AllSearchIntegrationTest PROPERTIES LABELS "integration")
		if (TARGET amule-media-probe)
			add_test (NAME MediaProbeUnavailableTest
				COMMAND ${Python3_EXECUTABLE}
					${CMAKE_CURRENT_SOURCE_DIR}/MediaProbeUnavailableTest.py
					$<TARGET_FILE:amuled> $<TARGET_FILE:amule-media-probe>
			)
			set_tests_properties (MediaProbeUnavailableTest PROPERTIES LABELS "integration")
		endif ()
		add_test (NAME SearchParamsRestoreIntegrationTest
			COMMAND ${Python3_EXECUTABLE}
				${CMAKE_CURRENT_SOURCE_DIR}/SearchParamsRestoreIntegrationTest.py $<TARGET_FILE:amuled>
		)
		set_tests_properties (SearchParamsRestoreIntegrationTest PROPERTIES LABELS "integration")
		add_test (NAME CategoryTagECTest
			COMMAND ${Python3_EXECUTABLE}
				${CMAKE_CURRENT_SOURCE_DIR}/CategoryTagECTest.py $<TARGET_FILE:amuled>
		)
		add_test (NAME KadSourceTagsECTest
			COMMAND ${Python3_EXECUTABLE}
				${CMAKE_CURRENT_SOURCE_DIR}/KadSourceTagsECTest.py $<TARGET_FILE:amuled>
		)
		add_test (NAME KadKeywordLimitsECTest
			COMMAND ${Python3_EXECUTABLE}
				${CMAKE_CURRENT_SOURCE_DIR}/KadKeywordLimitsECTest.py $<TARGET_FILE:amuled>
		)
		set_tests_properties (KadKeywordLimitsECTest PROPERTIES LABELS "integration")
		add_test (NAME KadSourceBuddyIdIntegrationTest
			COMMAND ${Python3_EXECUTABLE}
				${CMAKE_CURRENT_SOURCE_DIR}/KadSourceBuddyIdIntegrationTest.py $<TARGET_FILE:amuled>
		)
		set_tests_properties (KadSourceBuddyIdIntegrationTest PROPERTIES LABELS "integration")
		add_test (NAME KadSourceOwnAddressIntegrationTest
			COMMAND ${Python3_EXECUTABLE}
				${CMAKE_CURRENT_SOURCE_DIR}/KadSourceOwnAddressIntegrationTest.py $<TARGET_FILE:amuled>
		)
		set_tests_properties (KadSourceOwnAddressIntegrationTest PROPERTIES LABELS "integration")
		add_test (NAME KadSourceNatTransportsIntegrationTest
			COMMAND ${Python3_EXECUTABLE}
				${CMAKE_CURRENT_SOURCE_DIR}/KadSourceNatTransportsIntegrationTest.py $<TARGET_FILE:amuled>
		)
		set_tests_properties (KadSourceNatTransportsIntegrationTest PROPERTIES LABELS "integration")
		# One case per entry, so each fits the CI time limit.
		foreach (buddies IN ITEMS one two)
			add_test (NAME KadBuddyCallbackRetryIntegrationTest-${buddies}
				COMMAND ${Python3_EXECUTABLE}
					${CMAKE_CURRENT_SOURCE_DIR}/KadBuddyCallbackRetryIntegrationTest.py
					$<TARGET_FILE:amuled> ${buddies}
			)
			set_tests_properties (KadBuddyCallbackRetryIntegrationTest-${buddies}
				PROPERTIES LABELS "integration" SKIP_RETURN_CODE 77)
		endforeach ()
		# A firewalled target answers a Kad callback through its buddy, with and without the
		# requester's crypt fields or with obfuscation required, and a direct callback; and a
		# rendezvous and a direct NAT-T request over each NAT-T transport built. AMULE_TEST_FIND_BUDDY_AFTER_S starts its buddy
		# search in seconds, not five minutes.
		target_compile_definitions (amuled PRIVATE AMULE_KAD_BUDDY_TEST_HOOK)
		set (kad_buddy_target_cases plain crypt required required_late required_again direct)
		if (ENABLE_NAT_TRAVERSAL AND ENABLE_UTP)
			list (APPEND kad_buddy_target_cases utp direct_utp)
			if (ENABLE_IPV6)
				list (APPEND kad_buddy_target_cases utp6 utp6_firewalls)
			endif ()
		endif ()
		if (ENABLE_NAT_TRAVERSAL AND ENABLE_QUIC)
			list (APPEND kad_buddy_target_cases quic direct_quic)
			if (ENABLE_IPV6)
				list (APPEND kad_buddy_target_cases quic6 quic6_firewalls quic_blocked_ipv6 quic_proxy)
			endif ()
		endif ()
		foreach (relay IN LISTS kad_buddy_target_cases)
			add_test (NAME KadCallbackTargetIntegrationTest-${relay}
				COMMAND ${own_network} ${Python3_EXECUTABLE}
					${CMAKE_CURRENT_SOURCE_DIR}/KadCallbackTargetIntegrationTest.py
					$<TARGET_FILE:amuled> ${relay}
			)
			set_tests_properties (KadCallbackTargetIntegrationTest-${relay}
				PROPERTIES LABELS "integration" SKIP_RETURN_CODE 77)
		endforeach ()
		foreach (pointer IN ITEMS hit miss)
			add_test (NAME KadBuddyPointerResolveIntegrationTest-${pointer}
				COMMAND ${Python3_EXECUTABLE}
					${CMAKE_CURRENT_SOURCE_DIR}/KadBuddyPointerResolveIntegrationTest.py
					$<TARGET_FILE:amuled> ${pointer}
			)
			set_tests_properties (KadBuddyPointerResolveIntegrationTest-${pointer}
				PROPERTIES LABELS "integration" SKIP_RETURN_CODE 77)
		endforeach ()
		foreach (record IN ITEMS pointer ip6)
			add_test (NAME KadBuddyPointerType7IntegrationTest-${record}
				COMMAND ${Python3_EXECUTABLE}
					${CMAKE_CURRENT_SOURCE_DIR}/KadBuddyPointerType7IntegrationTest.py
					$<TARGET_FILE:amuled> ${record}
			)
			set_tests_properties (KadBuddyPointerType7IntegrationTest-${record}
				PROPERTIES LABELS "integration" SKIP_RETURN_CODE 77)
		endforeach ()
		add_test (NAME KadBuddyLifecycleIntegrationTest
			COMMAND ${Python3_EXECUTABLE}
				${CMAKE_CURRENT_SOURCE_DIR}/KadBuddyLifecycleIntegrationTest.py $<TARGET_FILE:amuled>
		)
		set_tests_properties (KadBuddyLifecycleIntegrationTest PROPERTIES LABELS "integration")
		# The requester side needs the punch schedule and a NAT-T transport to declare.
		if (ENABLE_NAT_TRAVERSAL)
			add_test (NAME KadRendezvousRequesterIntegrationTest
				COMMAND ${own_network} ${Python3_EXECUTABLE}
					${CMAKE_CURRENT_SOURCE_DIR}/KadRendezvousRequesterIntegrationTest.py
					$<TARGET_FILE:amuled>
			)
			set_tests_properties (KadRendezvousRequesterIntegrationTest
				PROPERTIES LABELS "integration" SKIP_RETURN_CODE 77)
		endif ()
		add_test (NAME KadLanModeIntegrationTest
			COMMAND ${Python3_EXECUTABLE}
				${CMAKE_CURRENT_SOURCE_DIR}/KadLanModeIntegrationTest.py $<TARGET_FILE:amuled>
		)
		set_tests_properties (KadLanModeIntegrationTest PROPERTIES LABELS "integration")
		add_test (NAME KadReceiverKeyLogIntegrationTest
			COMMAND ${Python3_EXECUTABLE}
				${CMAKE_CURRENT_SOURCE_DIR}/KadReceiverKeyLogIntegrationTest.py $<TARGET_FILE:amuled>
		)
		set_tests_properties (KadReceiverKeyLogIntegrationTest PROPERTIES LABELS "integration")
		add_test (NAME KadNodeProtectionIntegrationTest
			COMMAND ${Python3_EXECUTABLE}
				${CMAKE_CURRENT_SOURCE_DIR}/KadNodeProtectionIntegrationTest.py $<TARGET_FILE:amuled>
		)
		set_tests_properties (KadNodeProtectionIntegrationTest PROPERTIES LABELS "integration")
		add_test (NAME KadPacketValidationIntegrationTest
			COMMAND ${Python3_EXECUTABLE}
				${CMAKE_CURRENT_SOURCE_DIR}/KadPacketValidationIntegrationTest.py $<TARGET_FILE:amuled>
		)
		# AMULE_TEST_SOURCE_REASK_MIN makes a source due for a reask in a minute, not in 15 or more.
		target_compile_definitions (amuled PRIVATE AMULE_SOURCE_REASK_TEST_HOOK)
		set (udp_reask_ipv6)
		if (ENABLE_IPV6)
			set (udp_reask_ipv6 ipv6)
		endif ()
		# Its sources take any datagram but a reask as an error, so no other test's daemon may reach them.
		foreach (side IN ITEMS answer ask)
			add_test (NAME UdpReaskIntegrationTest-${side}
				COMMAND ${own_network} ${Python3_EXECUTABLE}
					${CMAKE_CURRENT_SOURCE_DIR}/UdpReaskIntegrationTest.py $<TARGET_FILE:amuled> ${side}
					${udp_reask_ipv6}
			)
			set_tests_properties (UdpReaskIntegrationTest-${side}
				PROPERTIES LABELS "integration" SKIP_RETURN_CODE 77)
		endforeach ()
		foreach (sender IN ITEMS client browse kad kad_hello server)
			# kad_hello needs public addresses.
			set (sender_network)
			if (sender STREQUAL kad_hello)
				set (sender_network ${own_network})
			endif ()
			add_test (NAME PacketRobustnessIntegrationTest-${sender}
				COMMAND ${sender_network} ${Python3_EXECUTABLE}
					${CMAKE_CURRENT_SOURCE_DIR}/PacketRobustnessIntegrationTest.py
					$<TARGET_FILE:amuled> ${sender}
			)
			set_tests_properties (PacketRobustnessIntegrationTest-${sender}
				PROPERTIES LABELS "integration" SKIP_RETURN_CODE 77)
		endforeach ()
		foreach (case IN ITEMS friends folders long)
			add_test (NAME BrowseIntegrationTest-${case}
				COMMAND ${Python3_EXECUTABLE}
					${CMAKE_CURRENT_SOURCE_DIR}/BrowseIntegrationTest.py
					$<TARGET_FILE:amuled> ${case}
			)
			set_tests_properties (BrowseIntegrationTest-${case}
				PROPERTIES LABELS "integration" SKIP_RETURN_CODE 77)
		endforeach ()
		foreach (case IN ITEMS entry address messages chat queued greets unlink)
			add_test (NAME FriendIdentityIntegrationTest-${case}
				COMMAND ${Python3_EXECUTABLE}
					${CMAKE_CURRENT_SOURCE_DIR}/FriendIdentityIntegrationTest.py
					$<TARGET_FILE:amuled> ${case}
			)
			set_tests_properties (FriendIdentityIntegrationTest-${case}
				PROPERTIES LABELS "integration" SKIP_RETURN_CODE 77)
		endforeach ()
		foreach (test_name KadSearchIntegrationTest CorruptPartIntegrationTest
				AICHAnswerIntegrationTest PartFileRestartIntegrationTest
				UnreadAnswersIntegrationTest UnreadablePartFileIntegrationTest)
			add_test (NAME ${test_name}
				COMMAND ${Python3_EXECUTABLE}
					${CMAKE_CURRENT_SOURCE_DIR}/${test_name}.py $<TARGET_FILE:amuled>
			)
			set_tests_properties (${test_name}
				PROPERTIES LABELS "integration" SKIP_RETURN_CODE 77)
		endforeach ()
		foreach (proxy IN ITEMS socks5 socks4 socks4a http)
			add_test (NAME ProxyServerConnectIntegrationTest-${proxy}
				COMMAND ${Python3_EXECUTABLE}
					${CMAKE_CURRENT_SOURCE_DIR}/ProxyServerConnectIntegrationTest.py
					$<TARGET_FILE:amuled> ${proxy}
			)
			set_tests_properties (ProxyServerConnectIntegrationTest-${proxy}
				PROPERTIES LABELS "integration" SKIP_RETURN_CODE 77)
		endforeach ()
		add_test (NAME KadLookupECTest
			COMMAND ${Python3_EXECUTABLE}
				${CMAKE_CURRENT_SOURCE_DIR}/KadLookupECTest.py $<TARGET_FILE:amuled>
		)
		set_tests_properties (KadLookupECTest PROPERTIES LABELS "integration")
		add_test (NAME DownloadPathIndexIntegrationTest
			COMMAND ${Python3_EXECUTABLE}
				${CMAKE_CURRENT_SOURCE_DIR}/DownloadPathIndexIntegrationTest.py $<TARGET_FILE:amuled>
		)
		set_tests_properties (DownloadPathIndexIntegrationTest PROPERTIES LABELS "integration")
		add_test (NAME SearchResultDownloadIntegrationTest
			COMMAND ${Python3_EXECUTABLE}
				${CMAKE_CURRENT_SOURCE_DIR}/SearchResultDownloadIntegrationTest.py $<TARGET_FILE:amuled>
		)
		set_tests_properties (SearchResultDownloadIntegrationTest PROPERTIES LABELS "integration")
		add_test (NAME SymlinkShareRootIntegrationTest
			COMMAND ${Python3_EXECUTABLE}
				${CMAKE_CURRENT_SOURCE_DIR}/SymlinkShareRootIntegrationTest.py $<TARGET_FILE:amuled>
		)
		set_tests_properties (SymlinkShareRootIntegrationTest PROPERTIES LABELS "integration")
		add_test (NAME ShareExclusionLifecycleIntegrationTest
			COMMAND ${Python3_EXECUTABLE}
				${CMAKE_CURRENT_SOURCE_DIR}/ShareExclusionLifecycleIntegrationTest.py $<TARGET_FILE:amuled>
		)
		set_tests_properties (ShareExclusionLifecycleIntegrationTest PROPERTIES LABELS "integration")
		add_test (NAME SharedDirFilesIntegrationTest
			COMMAND ${Python3_EXECUTABLE}
				${CMAKE_CURRENT_SOURCE_DIR}/SharedDirFilesIntegrationTest.py $<TARGET_FILE:amuled>
		)
		set_tests_properties (SharedDirFilesIntegrationTest PROPERTIES LABELS "integration")
		add_test (NAME SharedListDuringReloadIntegrationTest
			COMMAND ${Python3_EXECUTABLE}
				${CMAKE_CURRENT_SOURCE_DIR}/SharedListDuringReloadIntegrationTest.py $<TARGET_FILE:amuled>
		)
		set_tests_properties (SharedListDuringReloadIntegrationTest PROPERTIES LABELS "integration")
		add_test (NAME CategoryFolderSeparatorIntegrationTest
			COMMAND ${Python3_EXECUTABLE}
				${CMAKE_CURRENT_SOURCE_DIR}/CategoryFolderSeparatorIntegrationTest.py $<TARGET_FILE:amuled>
		)
		set_tests_properties (CategoryFolderSeparatorIntegrationTest PROPERTIES LABELS "integration")
		add_test (NAME CategorySaveIntegrationTest
			COMMAND ${Python3_EXECUTABLE}
				${CMAKE_CURRENT_SOURCE_DIR}/CategorySaveIntegrationTest.py $<TARGET_FILE:amuled>
		)
		set_tests_properties (CategorySaveIntegrationTest PROPERTIES LABELS "integration")
		add_test (NAME ShareWatcherMoveIntegrationTest
			COMMAND ${Python3_EXECUTABLE}
				${CMAKE_CURRENT_SOURCE_DIR}/ShareWatcherMoveIntegrationTest.py $<TARGET_FILE:amuled>
		)
		set_tests_properties (ShareWatcherMoveIntegrationTest PROPERTIES LABELS "integration")
		add_test (NAME ShareWatcherGrowingFileIntegrationTest
			COMMAND ${Python3_EXECUTABLE}
				${CMAKE_CURRENT_SOURCE_DIR}/ShareWatcherGrowingFileIntegrationTest.py $<TARGET_FILE:amuled>
		)
		set_tests_properties (ShareWatcherGrowingFileIntegrationTest PROPERTIES LABELS "integration")
		add_test (NAME ChatSpamFilterIntegrationTest
			COMMAND ${Python3_EXECUTABLE}
				${CMAKE_CURRENT_SOURCE_DIR}/ChatSpamFilterIntegrationTest.py
				$<TARGET_FILE:amuled> $<$<CONFIG:Debug>:--debug-build>
		)
		set_tests_properties (ChatSpamFilterIntegrationTest PROPERTIES LABELS "integration")
		if (BUILD_AMULEAPI)
			add_test (NAME ChatCaptchaIntegrationTest
				COMMAND ${Python3_EXECUTABLE}
					${CMAKE_SOURCE_DIR}/unittests/curl-tests/amuleapi/chat-captcha-peer.py
					--amuled $<TARGET_FILE:amuled> --amuleapi $<TARGET_FILE:amuleapi>
			)
			set_tests_properties (ChatCaptchaIntegrationTest PROPERTIES LABELS "integration")
			add_test (NAME ClientModHistoryIntegrationTest
				COMMAND ${Python3_EXECUTABLE}
					${CMAKE_CURRENT_SOURCE_DIR}/ClientModHistoryIntegrationTest.py
					--amuled $<TARGET_FILE:amuled> --amuleapi $<TARGET_FILE:amuleapi>
			)
			set_tests_properties (ClientModHistoryIntegrationTest PROPERTIES LABELS "integration")
			add_test (NAME ClientBanIntegrationTest
				COMMAND ${Python3_EXECUTABLE}
					${CMAKE_CURRENT_SOURCE_DIR}/ClientBanIntegrationTest.py
					--amuled $<TARGET_FILE:amuled> --amuleapi $<TARGET_FILE:amuleapi>
			)
			set_tests_properties (ClientBanIntegrationTest PROPERTIES LABELS "integration")
			add_test (NAME CategoryIndexWidthIntegrationTest
				COMMAND ${Python3_EXECUTABLE}
					${CMAKE_CURRENT_SOURCE_DIR}/CategoryIndexWidthIntegrationTest.py
					--amuled $<TARGET_FILE:amuled> --amuleapi $<TARGET_FILE:amuleapi>
			)
			set_tests_properties (CategoryIndexWidthIntegrationTest PROPERTIES LABELS "integration")
			add_test (NAME CategoryLimitIntegrationTest
				COMMAND ${Python3_EXECUTABLE}
					${CMAKE_CURRENT_SOURCE_DIR}/CategoryLimitIntegrationTest.py
					--amuled $<TARGET_FILE:amuled> --amuleapi $<TARGET_FILE:amuleapi>
			)
			set_tests_properties (CategoryLimitIntegrationTest PROPERTIES LABELS "integration")
		endif ()
		if (BUILD_MONOLITHIC AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
			find_program (AMULE_XVFB_RUN xvfb-run)
			set (SERVER_LIST_GUI_TEST_COMMAND ${Python3_EXECUTABLE}
				${CMAKE_CURRENT_SOURCE_DIR}/ServerListGuiIntegrationTest.py
				$<TARGET_FILE:amule> $<TARGET_FILE:amuled>)
			if (AMULE_XVFB_RUN)
				add_test (NAME ServerListGuiIntegrationTest
					COMMAND ${AMULE_XVFB_RUN} -a ${SERVER_LIST_GUI_TEST_COMMAND})
			else ()
				add_test (NAME ServerListGuiIntegrationTest COMMAND ${SERVER_LIST_GUI_TEST_COMMAND})
			endif ()
			set_tests_properties (ServerListGuiIntegrationTest PROPERTIES SKIP_RETURN_CODE 77 LABELS "integration")
			set (LINKS_ALERT_GUI_TEST_COMMAND ${Python3_EXECUTABLE}
				${CMAKE_CURRENT_SOURCE_DIR}/ED2KLinksAlertGuiIntegrationTest.py
				$<TARGET_FILE:amule> $<TARGET_FILE:amuled>)
			if (AMULE_XVFB_RUN)
				add_test (NAME ED2KLinksAlertGuiIntegrationTest
					COMMAND ${AMULE_XVFB_RUN} -a ${LINKS_ALERT_GUI_TEST_COMMAND})
			else ()
				add_test (NAME ED2KLinksAlertGuiIntegrationTest COMMAND ${LINKS_ALERT_GUI_TEST_COMMAND})
			endif ()
			set_tests_properties (ED2KLinksAlertGuiIntegrationTest PROPERTIES SKIP_RETURN_CODE 77 LABELS "integration")
			# The test needs a screen without a window manager, and a tray icon aMule keeps without a tray.
			if (AMULE_XVFB_RUN AND WITH_LIBAYATANA_APPINDICATOR)
				add_test (NAME StartInTrayGuiIntegrationTest
					COMMAND ${AMULE_XVFB_RUN} -a ${Python3_EXECUTABLE}
						${CMAKE_CURRENT_SOURCE_DIR}/StartInTrayGuiIntegrationTest.py
						$<TARGET_FILE:amule> $<TARGET_FILE:amuled>)
				set_tests_properties (StartInTrayGuiIntegrationTest PROPERTIES LABELS "integration")
			endif ()
		endif ()
		if (BUILD_REMOTEGUI AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
			find_program (AMULE_XVFB_RUN xvfb-run)
			set (REMOTE_GUI_HASH_TEST_COMMAND ${Python3_EXECUTABLE}
				${CMAKE_CURRENT_SOURCE_DIR}/RemoteGuiUserHashIntegrationTest.py
				$<TARGET_FILE:amulegui> $<TARGET_FILE:amuled>)
			if (AMULE_XVFB_RUN)
				add_test (NAME RemoteGuiUserHashIntegrationTest
					COMMAND ${AMULE_XVFB_RUN} -a ${REMOTE_GUI_HASH_TEST_COMMAND})
			else ()
				add_test (NAME RemoteGuiUserHashIntegrationTest COMMAND ${REMOTE_GUI_HASH_TEST_COMMAND})
			endif ()
			set_tests_properties (RemoteGuiUserHashIntegrationTest PROPERTIES SKIP_RETURN_CODE 77 LABELS "integration")
		endif ()
		add_test (NAME ServerListSourcesIntegrationTest
			COMMAND ${Python3_EXECUTABLE}
				${CMAKE_CURRENT_SOURCE_DIR}/ServerListSourcesIntegrationTest.py $<TARGET_FILE:amuled>
		)
		set_tests_properties (ServerListSourcesIntegrationTest PROPERTIES LABELS "integration")
		add_test (NAME SharedFileReverifyIntegrationTest
			COMMAND ${Python3_EXECUTABLE} -u
				${CMAKE_CURRENT_SOURCE_DIR}/SharedFileReverifyIntegrationTest.py $<TARGET_FILE:amuled>
		)
		set_tests_properties (SharedFileReverifyIntegrationTest PROPERTIES LABELS "reverify")
		add_test (NAME StartPausedIntegrationTest
			COMMAND ${Python3_EXECUTABLE} -u
				${CMAKE_CURRENT_SOURCE_DIR}/StartPausedIntegrationTest.py $<TARGET_FILE:amuled>
		)
		set_tests_properties (StartPausedIntegrationTest PROPERTIES LABELS "integration")
		add_test (NAME PartialUpdatePollingIntegrationTest
			COMMAND ${Python3_EXECUTABLE} -u
				${CMAKE_CURRENT_SOURCE_DIR}/PartialUpdatePollingIntegrationTest.py $<TARGET_FILE:amuled>
		)
		set_tests_properties (PartialUpdatePollingIntegrationTest PROPERTIES LABELS "integration")
		add_test (NAME ECGetUpdateDetailIntegrationTest
			COMMAND ${Python3_EXECUTABLE} -u
				${CMAKE_CURRENT_SOURCE_DIR}/ECGetUpdateDetailIntegrationTest.py $<TARGET_FILE:amuled>
		)
		set_tests_properties (ECGetUpdateDetailIntegrationTest PROPERTIES LABELS "integration")
		add_test (NAME KnownHistoryIntegrationTest
			COMMAND ${Python3_EXECUTABLE}
				${CMAKE_CURRENT_SOURCE_DIR}/KnownHistoryIntegrationTest.py $<TARGET_FILE:amuled>
		)
		set_tests_properties (KnownHistoryIntegrationTest PROPERTIES LABELS "integration")
		add_test (NAME KnownMetKadAckIntegrationTest
			COMMAND ${Python3_EXECUTABLE}
				${CMAKE_CURRENT_SOURCE_DIR}/KnownMetKadAckIntegrationTest.py $<TARGET_FILE:amuled>
		)
		set_tests_properties (KnownMetKadAckIntegrationTest PROPERTIES LABELS "integration")
		add_test (NAME GlobalSourceRequestIntegrationTest
			COMMAND ${Python3_EXECUTABLE} -u
				${CMAKE_CURRENT_SOURCE_DIR}/GlobalSourceRequestIntegrationTest.py $<TARGET_FILE:amuled>
		)
		set_tests_properties (GlobalSourceRequestIntegrationTest PROPERTIES LABELS "integration")
		add_test (NAME GlobalSearchSilentServerIntegrationTest
			COMMAND ${Python3_EXECUTABLE} -u
				${CMAKE_CURRENT_SOURCE_DIR}/GlobalSearchSilentServerIntegrationTest.py $<TARGET_FILE:amuled>
		)
		set_tests_properties (GlobalSearchSilentServerIntegrationTest PROPERTIES LABELS "integration")
		add_test (NAME GlobalSearchSizeLimitIntegrationTest
			COMMAND ${Python3_EXECUTABLE} -u
				${CMAKE_CURRENT_SOURCE_DIR}/GlobalSearchSizeLimitIntegrationTest.py $<TARGET_FILE:amuled>
		)
		set_tests_properties (GlobalSearchSizeLimitIntegrationTest PROPERTIES LABELS "integration")
		add_test (NAME SearchPagesIntegrationTest
			COMMAND ${Python3_EXECUTABLE} -u
				${CMAKE_CURRENT_SOURCE_DIR}/SearchPagesIntegrationTest.py $<TARGET_FILE:amuled>
		)
		set_tests_properties (SearchPagesIntegrationTest PROPERTIES LABELS "integration")
		add_test (NAME SearchResultTagsIntegrationTest
			COMMAND ${Python3_EXECUTABLE} -u
				${CMAKE_CURRENT_SOURCE_DIR}/SearchResultTagsIntegrationTest.py $<TARGET_FILE:amuled>
		)
		set_tests_properties (SearchResultTagsIntegrationTest PROPERTIES LABELS "integration")
		add_test (NAME ServerObfuscationPortIntegrationTest
			COMMAND ${Python3_EXECUTABLE} -u
				${CMAKE_CURRENT_SOURCE_DIR}/ServerObfuscationPortIntegrationTest.py $<TARGET_FILE:amuled>
		)
		set_tests_properties (ServerObfuscationPortIntegrationTest PROPERTIES LABELS "integration")
		add_test (NAME PacketReceiveIntegrationTest
			COMMAND ${Python3_EXECUTABLE}
				${CMAKE_CURRENT_SOURCE_DIR}/PacketReceiveIntegrationTest.py $<TARGET_FILE:amuled>
		)
		set_tests_properties (PacketReceiveIntegrationTest PROPERTIES LABELS "integration")
		add_test (NAME SourceExchangeIntegrationTest
			COMMAND ${Python3_EXECUTABLE} -u
				${CMAKE_CURRENT_SOURCE_DIR}/SourceExchangeIntegrationTest.py $<TARGET_FILE:amuled>
		)
		set_tests_properties (SourceExchangeIntegrationTest PROPERTIES
			LABELS "integration" TIMEOUT 180 SKIP_RETURN_CODE 77)
		add_test (NAME ServerListFallbackIntegrationTest
			COMMAND ${Python3_EXECUTABLE}
				${CMAKE_CURRENT_SOURCE_DIR}/ServerListFallbackIntegrationTest.py $<TARGET_FILE:amuled>
		)
		set_tests_properties (ServerListFallbackIntegrationTest PROPERTIES LABELS "integration")
		if (BUILD_AMULEAPI)
			add_test (NAME ServerListFallbackApiIntegrationTest
				COMMAND ${Python3_EXECUTABLE}
					${CMAKE_CURRENT_SOURCE_DIR}/ServerListFallbackIntegrationTest.py
					$<TARGET_FILE:amuled> $<TARGET_FILE:amuleapi>
			)
			set_tests_properties (ServerListFallbackApiIntegrationTest PROPERTIES LABELS "integration")
		endif ()
		add_test (NAME ServerTrustIntegrationTest
			COMMAND ${Python3_EXECUTABLE}
				${CMAKE_CURRENT_SOURCE_DIR}/ServerTrustIntegrationTest.py $<TARGET_FILE:amuled>
		)
		if (CMAKE_SYSTEM_NAME STREQUAL "Linux")
			add_test (NAME ServerKeepaliveIntegrationTest
				COMMAND ${Python3_EXECUTABLE}
					${CMAKE_CURRENT_SOURCE_DIR}/ServerKeepaliveIntegrationTest.py $<TARGET_FILE:amuled>
			)
			set_tests_properties (ServerKeepaliveIntegrationTest PROPERTIES LABELS "integration")
		endif ()
		add_test (NAME ServerLoginRejectedIntegrationTest
			COMMAND ${Python3_EXECUTABLE}
				${CMAKE_CURRENT_SOURCE_DIR}/ServerLoginRejectedIntegrationTest.py $<TARGET_FILE:amuled>
		)
		set_tests_properties (ServerLoginRejectedIntegrationTest PROPERTIES LABELS "integration")
		add_test (NAME ServerCallbackFailIntegrationTest
			COMMAND ${Python3_EXECUTABLE}
				${CMAKE_CURRENT_SOURCE_DIR}/ServerCallbackFailIntegrationTest.py $<TARGET_FILE:amuled>
		)
		set_tests_properties (ServerCallbackFailIntegrationTest PROPERTIES LABELS "integration")
		# A free upload slot goes to a waiting LowID peer that the uploader calls back, here through
		# its server; with NAT traversal also through a hole punch, below.
		foreach (case server refused buddy)
			add_test (NAME UploadCallbackIntegrationTest-${case}
				COMMAND ${Python3_EXECUTABLE}
					${CMAKE_CURRENT_SOURCE_DIR}/UploadCallbackIntegrationTest.py $<TARGET_FILE:amuled> ${case}
			)
			set_tests_properties (UploadCallbackIntegrationTest-${case} PROPERTIES LABELS "integration")
		endforeach ()
		# A LowID source dials the downloader back when their server relays the callback request.
		set (server_callbacks ipv4)
		if (ENABLE_IPV6)
			list (APPEND server_callbacks ipv6)
		endif ()
		foreach (family ${server_callbacks})
			add_test (NAME ServerCallbackIntegrationTest-${family}
				COMMAND ${Python3_EXECUTABLE}
					${CMAKE_CURRENT_SOURCE_DIR}/ServerCallbackIntegrationTest.py
					$<TARGET_FILE:amuled> ${family}
			)
			set_tests_properties (ServerCallbackIntegrationTest-${family} PROPERTIES LABELS "integration")
		endforeach ()
		# A daemon downloads from another over TCP from its own dial, plain and obfuscated, as a LowID
		# with the same public IP, and over TCP6 on ::1.
		set (tcp_downloads plain obfuscated required mismatch shared_ip)
		if (ENABLE_IPV6)
			list (APPEND tcp_downloads ipv6)
		endif ()
		foreach (tcp_download ${tcp_downloads})
			add_test (NAME TcpDownloadIntegrationTest-${tcp_download}
				COMMAND ${Python3_EXECUTABLE}
					${CMAKE_CURRENT_SOURCE_DIR}/TcpDownloadIntegrationTest.py
					$<TARGET_FILE:amuled> ${tcp_download}
			)
			set_tests_properties (TcpDownloadIntegrationTest-${tcp_download}
				PROPERTIES LABELS "integration" SKIP_RETURN_CODE 77)
		endforeach ()
		# Kad takes no loopback contact, and checks its own firewall state only among public addresses.
		if (own_network)
			# Its servers have public addresses, which the IP filter needs.
			add_test (NAME ServerFilterReconnectIntegrationTest
				COMMAND ${own_network} ${Python3_EXECUTABLE}
					${CMAKE_CURRENT_SOURCE_DIR}/ServerFilterReconnectIntegrationTest.py $<TARGET_FILE:amuled>
			)
			set_tests_properties (ServerFilterReconnectIntegrationTest PROPERTIES LABELS "integration")
			if (ENABLE_IPV6)
				add_test (NAME IPv6AddressChangeIntegrationTest
					COMMAND ${own_network} ${Python3_EXECUTABLE}
						${CMAKE_CURRENT_SOURCE_DIR}/IPv6AddressChangeIntegrationTest.py $<TARGET_FILE:amuled>
				)
				set_tests_properties (IPv6AddressChangeIntegrationTest PROPERTIES LABELS "integration")
				if (ENABLE_UPNP)
					add_test (NAME IPv6PinholeLossIntegrationTest
						COMMAND ${own_network} ${Python3_EXECUTABLE}
							${CMAKE_CURRENT_SOURCE_DIR}/IPv6PinholeLossIntegrationTest.py $<TARGET_FILE:amuled>
					)
					set_tests_properties (IPv6PinholeLossIntegrationTest PROPERTIES LABELS "integration")
				endif ()
			endif ()
			foreach (case IN ITEMS early_filter login timeout)
				add_test (NAME ServerAttemptsIntegrationTest-${case}
					COMMAND ${own_network} ${Python3_EXECUTABLE}
						${CMAKE_CURRENT_SOURCE_DIR}/ServerAttemptsIntegrationTest.py $<TARGET_FILE:amuled> ${case}
				)
				set_tests_properties (ServerAttemptsIntegrationTest-${case} PROPERTIES LABELS "integration")
			endforeach ()
			if (ENABLE_UPNP)
				add_test (NAME HeldConnectIntegrationTest
					COMMAND ${own_network} ${Python3_EXECUTABLE}
						${CMAKE_CURRENT_SOURCE_DIR}/HeldConnectIntegrationTest.py $<TARGET_FILE:amuled>
				)
				set_tests_properties (HeldConnectIntegrationTest PROPERTIES LABELS "integration")
				foreach (case IN ITEMS mapped remapped kad refused silent old high port dropped plain_test)
					add_test (NAME ServerPortRecheckIntegrationTest-${case}
						COMMAND ${own_network} ${Python3_EXECUTABLE}
							${CMAKE_CURRENT_SOURCE_DIR}/ServerPortRecheckIntegrationTest.py
							$<TARGET_FILE:amuled> ${case}
					)
					set_tests_properties (ServerPortRecheckIntegrationTest-${case}
						PROPERTIES LABELS "integration" SKIP_RETURN_CODE 77)
				endforeach ()
			endif ()
			foreach (kad_check open bootstrap firewalled outside_port)
				add_test (NAME KadFirewallCheckIntegrationTest-${kad_check}
					COMMAND ${own_network} ${Python3_EXECUTABLE}
						${CMAKE_CURRENT_SOURCE_DIR}/KadFirewallCheckIntegrationTest.py
						$<TARGET_FILE:amuled> ${kad_check}
				)
				set_tests_properties (KadFirewallCheckIntegrationTest-${kad_check}
					PROPERTIES LABELS "integration" SKIP_RETURN_CODE 77)
			endforeach ()
			foreach (diagnostics Distribution Lookup)
				add_test (NAME KadPopulated${diagnostics}ECTest
					COMMAND ${own_network} ${Python3_EXECUTABLE}
						${CMAKE_CURRENT_SOURCE_DIR}/Kad${diagnostics}ECTest.py $<TARGET_FILE:amuled>
						--populated
				)
				set_tests_properties (KadPopulated${diagnostics}ECTest
					PROPERTIES LABELS "integration" SKIP_RETURN_CODE 77)
			endforeach ()
		endif ()
		add_test (NAME KadFirewallCheckerIntegrationTest
			COMMAND ${Python3_EXECUTABLE}
				${CMAKE_CURRENT_SOURCE_DIR}/KadFirewallCheckerIntegrationTest.py $<TARGET_FILE:amuled>
		)
		set_tests_properties (KadFirewallCheckerIntegrationTest
			PROPERTIES LABELS "integration" SKIP_RETURN_CODE 77)
		if (ENABLE_NAT_TRAVERSAL)
			add_test (NAME LowIdHolePunchFailIntegrationTest
				COMMAND ${Python3_EXECUTABLE}
					${CMAKE_CURRENT_SOURCE_DIR}/LowIdHolePunchFailIntegrationTest.py $<TARGET_FILE:amuled>
			)
			set_tests_properties (LowIdHolePunchFailIntegrationTest PROPERTIES LABELS "integration")
			# These run daemons on a private IPv4. A daemon waiting on a server punch dials any punch
			# from that address, and every punch sweeps nearby ports, so two of them must not share
			# it: each gets a network of its own, else they run one at a time on this host's private
			# IPv4, and skip without one.
			function (add_server_punch_test name script)
				add_test (NAME ${name}
					COMMAND ${own_network} ${Python3_EXECUTABLE}
						${CMAKE_CURRENT_SOURCE_DIR}/${script} $<TARGET_FILE:amuled> ${ARGN}
				)
				set_tests_properties (${name} PROPERTIES LABELS "integration" SKIP_RETURN_CODE 77)
				if (NOT own_network)
					set_tests_properties (${name} PROPERTIES RESOURCE_LOCK private_ipv4_server_punch)
				endif ()
			endfunction ()
			add_server_punch_test (ForeignCallbackChatIntegrationTest
				ForeignCallbackChatIntegrationTest.py)
			add_test (NAME LowIdHolePunchLimitIntegrationTest
				COMMAND ${Python3_EXECUTABLE}
					${CMAKE_CURRENT_SOURCE_DIR}/LowIdHolePunchLimitIntegrationTest.py $<TARGET_FILE:amuled>
			)
			set_tests_properties (LowIdHolePunchLimitIntegrationTest PROPERTIES LABELS "integration")
			# The server punches two daemons to each other on ::1, over IPv6 alone, after an IPv4 dial
			# that brings no stream, or with obfuscation required.
			if (ENABLE_IPV6)
				set (server_punch_ipv6_cases)
				if (ENABLE_QUIC)
					list (APPEND server_punch_ipv6_cases quic quic_fallback quic_require)
				endif ()
				if (ENABLE_UTP)
					list (APPEND server_punch_ipv6_cases utp utp_fallback utp_require)
				endif ()
				foreach (case IN LISTS server_punch_ipv6_cases)
					add_test (NAME ServerPunchIPv6IntegrationTest-${case}
						COMMAND ${Python3_EXECUTABLE}
							${CMAKE_CURRENT_SOURCE_DIR}/ServerPunchIPv6IntegrationTest.py
							$<TARGET_FILE:amuled> ${case}
					)
					set_tests_properties (ServerPunchIPv6IntegrationTest-${case}
						PROPERTIES LABELS "integration")
				endforeach ()
			endif ()
			set (crossed_dial_transports)
			if (ENABLE_UTP)
				list (APPEND crossed_dial_transports utp)
			endif ()
			if (ENABLE_QUIC)
				list (APPEND crossed_dial_transports quic)
			endif ()
			# One side prefers QUIC, the other uTP: a QUIC and a uTP stream cross.
			if (ENABLE_UTP AND ENABLE_QUIC)
				list (APPEND crossed_dial_transports mixed)
			endif ()
			foreach (transport IN LISTS crossed_dial_transports)
				add_server_punch_test (CrossedDialIntegrationTest-${transport}
					CrossedDialIntegrationTest.py ${transport})
			endforeach ()
			# A dial that fails over one transport goes on over the other; needs both.
			if (ENABLE_UTP AND ENABLE_QUIC)
				foreach (fallback quic_to_utp utp_to_quic caps_moves_to_quic utp_refused prefers_utp)
					add_server_punch_test (NatTFallbackIntegrationTest-${fallback}
						NatTFallbackIntegrationTest.py ${fallback})
				endforeach ()
			endif ()
			# With uTP, a peer that does not obfuscate also opens a plain uTP stream.
			set (natt_obfuscation_utp)
			if (ENABLE_UTP)
				set (natt_obfuscation_utp utp)
			endif ()
			foreach (natt_obfuscation
				supported unsupported unsupported_required supported_required
				supported_dot_zero)
				add_server_punch_test (NatTObfuscationIntegrationTest-${natt_obfuscation}
					NatTObfuscationIntegrationTest.py ${natt_obfuscation} ${natt_obfuscation_utp})
			endforeach ()
			# Probes both transports, so it needs both.
			if (ENABLE_UTP AND ENABLE_QUIC)
				add_server_punch_test (NatTAdmissionIntegrationTest NatTAdmissionIntegrationTest.py)
			endif ()
			# Under "require obfuscation" no 0x9F goes plain, and an owed one goes once the key arrives.
			# With IPv6 a server on ::1 gets them too.
			set (keepalive_ipv6)
			if (ENABLE_IPV6)
				set (keepalive_ipv6 ipv6)
			endif ()
			foreach (keepalive supported required)
				add_server_punch_test (NatTKeepaliveObfuscationIntegrationTest-${keepalive}
					NatTKeepaliveObfuscationIntegrationTest.py ${keepalive} ${keepalive_ipv6})
			endforeach ()
			# A forwarded NAT callback makes its target dial the requester: also after a refused hole
			# punch, with obfuscation required, over the other transport when the first fails, when the
			# server's first status answer comes after the source, and when the target has no UDP key of
			# the server yet.
			set (nat_callbacks)
			# The same through the server of a source on another server, also when the source's NAT maps
			# a port per destination, and over IPv6 when IPv4 leads nowhere.
			set (foreign_callbacks)
			if (ENABLE_QUIC)
				list (APPEND nat_callbacks
					tcp udp after_punch require_quic late_status late_target_key
					lost_target_key unanswered_target_ping new_target_ip
					new_target_ip_twice)
				list (APPEND foreign_callbacks quic quic_moved_port)
				if (ENABLE_IPV6)
					list (APPEND foreign_callbacks quic_ipv6 quic_ipv6_known)
				endif ()
			endif ()
			if (ENABLE_UTP)
				list (APPEND nat_callbacks require_utp)
				list (APPEND foreign_callbacks utp utp_moved_port)
				if (ENABLE_IPV6)
					list (APPEND foreign_callbacks utp_ipv6)
				endif ()
			endif ()
			if (ENABLE_UTP AND ENABLE_QUIC)
				list (APPEND nat_callbacks quic_to_utp utp_to_quic)
			endif ()
			foreach (callback IN LISTS nat_callbacks)
				add_server_punch_test (NatCallbackIntegrationTest-${callback}
					NatCallbackIntegrationTest.py ${callback})
			endforeach ()
			foreach (callback IN LISTS foreign_callbacks)
				add_server_punch_test (ForeignCallbackIntegrationTest-${callback}
					ForeignCallbackIntegrationTest.py ${callback})
			endforeach ()
			add_server_punch_test (UploadCallbackIntegrationTest-punch
				UploadCallbackIntegrationTest.py punch)
			# A hello ends a NAT-T dial, whichever stream brings it.
			if (ENABLE_UTP)
				set (dial_ends
					hole_punch syn_ack_lost hello_on_dial source_hello_on_dial source_tcp_hello
					other_host_hello source_own_hello source_answered_dial
					source_callback_hello nat_callback syn_winner syn_winner_requester
					syn_winner_hash syn_loser)
				# Its QUIC dial would go on over uTP.
				if (ENABLE_QUIC)
					list (APPEND dial_ends
						quic_dial source_quic_dial_hello quic_caps_deadline)
				endif ()
				foreach (dial_end ${dial_ends})
					add_server_punch_test (NatTDialEndIntegrationTest-${dial_end}
						NatTDialEndIntegrationTest.py ${dial_end})
				endforeach ()
			endif ()
			if (ENABLE_QUIC)
				foreach (rebinding uploader_moves downloader_moves)
					add_server_punch_test (QuicRebindingIntegrationTest-${rebinding}
						QuicRebindingIntegrationTest.py ${rebinding})
				endforeach ()
			endif ()
		endif ()
		if (ENABLE_IPV6)
			add_test (NAME ServerIPv6CallbackIntegrationTest
				COMMAND ${Python3_EXECUTABLE}
					${CMAKE_CURRENT_SOURCE_DIR}/ServerIPv6CallbackIntegrationTest.py $<TARGET_FILE:amuled>
			)
			set_tests_properties (ServerIPv6CallbackIntegrationTest PROPERTIES LABELS "integration")
			set (ipv6_state_command ${Python3_EXECUTABLE}
				${CMAKE_CURRENT_SOURCE_DIR}/IPv6AdvertisingStateIntegrationTest.py $<TARGET_FILE:amuled>)
			if (BUILD_AMULECMD)
				list (APPEND ipv6_state_command --amulecmd $<TARGET_FILE:amulecmd>)
			endif ()
			add_test (NAME IPv6AdvertisingStateIntegrationTest COMMAND ${ipv6_state_command})
			set_tests_properties (IPv6AdvertisingStateIntegrationTest PROPERTIES LABELS "integration")
		endif ()
		# The ed2k helper writes ED2KLinks too; checked when it is built.
		set (ED2K_HELPER "")
		if (BUILD_ED2K)
			set (ED2K_HELPER $<TARGET_FILE:ed2k>)
		endif ()
		add_test (NAME ED2KLinkIntegrationTest
			COMMAND ${Python3_EXECUTABLE}
				${CMAKE_CURRENT_SOURCE_DIR}/ED2KLinkIntegrationTest.py $<TARGET_FILE:amuled>
				${ED2K_HELPER}
		)
		add_test (NAME CancelCompletedIntegrationTest
			COMMAND ${Python3_EXECUTABLE}
				${CMAKE_CURRENT_SOURCE_DIR}/CancelCompletedIntegrationTest.py $<TARGET_FILE:amuled>
		)
		add_test (NAME UnwritableTagIntegrationTest
			COMMAND ${Python3_EXECUTABLE}
				${CMAKE_CURRENT_SOURCE_DIR}/UnwritableTagIntegrationTest.py $<TARGET_FILE:amuled>
		)
		add_test (NAME DuplicatePartFileIntegrationTest
			COMMAND ${Python3_EXECUTABLE}
				${CMAKE_CURRENT_SOURCE_DIR}/DuplicatePartFileIntegrationTest.py $<TARGET_FILE:amuled>
		)
		set_tests_properties (DuplicatePartFileIntegrationTest PROPERTIES LABELS "integration" SKIP_RETURN_CODE 77)
		if (BUILD_AMULECMD)
			add_test (NAME RemoteConfPermissionsTest
				COMMAND ${Python3_EXECUTABLE}
					${CMAKE_CURRENT_SOURCE_DIR}/RemoteConfPermissionsTest.py $<TARGET_FILE:amulecmd>
			)
		endif ()
		if (BUILD_AMULEAPI AND BUILD_AMULECMD)
			add_test (NAME AllSearchClientCapabilityTest
				COMMAND ${Python3_EXECUTABLE}
					${CMAKE_CURRENT_SOURCE_DIR}/AllSearchClientCapabilityTest.py
					$<TARGET_FILE:amuleapi> $<TARGET_FILE:amulecmd>
			)
			set_tests_properties (AllSearchClientCapabilityTest PROPERTIES LABELS "integration")
		endif ()
	endif ()
endif ()

# Exercise search parsing and capability checks through the real text client.
if (BUILD_AMULECMD AND Python3_Interpreter_FOUND)
	add_test (NAME AmulecmdSearchTest
		COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/AmulecmdSearchTest.py
			$<TARGET_FILE:amulecmd>)
	set_tests_properties (AmulecmdSearchTest PROPERTIES LABELS "integration" SKIP_RETURN_CODE 77)
	if (ENABLE_INTEGRATION_TESTS AND BUILD_DAEMON AND UNIX AND NOT APPLE)
		add_test (NAME AmulecmdSearchIntegrationTest
			COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/AmulecmdSearchIntegrationTest.py
				$<TARGET_FILE:amuled> $<TARGET_FILE:amulecmd>)
		set_tests_properties (AmulecmdSearchIntegrationTest PROPERTIES LABELS "integration" SKIP_RETURN_CODE 77)
	endif ()
endif ()

# Verify shutdown reaches the core before the text client exits.
if (BUILD_AMULECMD AND Python3_Interpreter_FOUND)
	add_test (NAME AmulecmdShutdownTest
		COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/AmulecmdShutdownTest.py
			$<TARGET_FILE:amulecmd>)
	# 60 s lane. Windows Debug runners rarely stall it for 8-10 s; the cause is not known.
	set_tests_properties (AmulecmdShutdownTest PROPERTIES LABELS "slow")
endif ()

# Exercise native scrolling/sizer behavior without starting the aMule application.
# MuleUnit defines wxUSE_GUI=0, so this test owns a minimal wxApp instead.
if (TARGET wxWidgets::CORE)
	add_executable (SearchMetadataPanelTest
		SearchMetadataPanelTest.cpp
		${CMAKE_SOURCE_DIR}/src/SearchMetadataPanel.cpp
	)
	add_dependencies (SearchMetadataPanelTest generate_ECCodes.h generate_ECTagTypes.h)
	if (WIN32)
		target_sources (SearchMetadataPanelTest PRIVATE DialogLayoutTest.rc)
	endif()
	target_include_directories (SearchMetadataPanelTest PRIVATE
		${CMAKE_BINARY_DIR} ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/src/include
		${CMAKE_SOURCE_DIR}/src/libs ${CMAKE_BINARY_DIR}/src/libs
		${CMAKE_BINARY_DIR}/src/libs/ec/cpp)
	target_link_libraries (SearchMetadataPanelTest PRIVATE wxWidgets::CORE mulecommon)
	add_test (NAME SearchMetadataPanelTest COMMAND SearchMetadataPanelTest)
	set_tests_properties (SearchMetadataPanelTest PROPERTIES SKIP_RETURN_CODE 77 LABELS "gui")

	add_gui_test (LicensesDialogTest LABELS gui)
	target_sources (LicensesDialogTest PRIVATE ${CMAKE_SOURCE_DIR}/src/LicensesDialog.cpp)
	target_link_libraries (LicensesDialogTest PRIVATE licensetext)
	target_compile_definitions (LicensesDialogTest PRIVATE SOURCE_ROOT="${CMAKE_SOURCE_DIR}")

	add_gui_test (ConnectionStatusLabelTest LABELS gui)
	add_gui_test (TransferRateLabelTest LABELS gui)
	add_gui_test (DownloadPercentageDrawingTest LABELS gui)

	add_executable (DialogLayoutTest DialogLayoutTest.cpp)
	if (WIN32)
		target_sources (DialogLayoutTest PRIVATE DialogLayoutTest.rc)
	endif()
	target_include_directories (DialogLayoutTest PRIVATE
		${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/src/libs)
	target_link_libraries (DialogLayoutTest PRIVATE wxWidgets::CORE mulecommon)
	add_test (NAME DialogLayoutTest COMMAND DialogLayoutTest)
	# 60 s lane. It shows a dozen real dialogs; macOS runners take 2-8 s and once passed 10 s.
	set_tests_properties (DialogLayoutTest PROPERTIES SKIP_RETURN_CODE 77 LABELS "slow")
	add_executable (EditServerListDlgTest
		EditServerListDlgTest.cpp
		${CMAKE_SOURCE_DIR}/src/EditServerListDlg.cpp
	)
	if (WIN32)
		target_sources (EditServerListDlgTest PRIVATE DialogLayoutTest.rc)
	endif()
	target_include_directories (EditServerListDlgTest PRIVATE
		${CMAKE_BINARY_DIR} ${CMAKE_SOURCE_DIR}/src
		${CMAKE_SOURCE_DIR}/src/include ${CMAKE_SOURCE_DIR}/src/libs)
	target_link_libraries (EditServerListDlgTest PRIVATE wxWidgets::CORE)
	add_test (NAME EditServerListDlgTest COMMAND EditServerListDlgTest)
	set_tests_properties (EditServerListDlgTest PROPERTIES SKIP_RETURN_CODE 77)
	add_gui_test (BandwidthLimitSliderTest)
endif()

# Shutdown repainting must not dispatch callbacks against partially destroyed core objects.
if (TARGET wxWidgets::CORE)
	add_executable (ShutdownStatusTest
		ShutdownStatusTest.cpp
		${CMAKE_SOURCE_DIR}/src/SplashScreen.cpp
		${CMAKE_SOURCE_DIR}/src/CamuleArtProvider.cpp
		${CMAKE_SOURCE_DIR}/src/icons/icon_data.c
		${CMAKE_SOURCE_DIR}/src/LoggerConsole.cpp
	)
	if (WIN32)
		target_sources (ShutdownStatusTest PRIVATE DialogLayoutTest.rc)
	endif()
	target_include_directories (ShutdownStatusTest PRIVATE
		${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/src/libs ${CMAKE_BINARY_DIR}/src/libs
		${CMAKE_SOURCE_DIR}/src/include ${CMAKE_BINARY_DIR})
	target_link_libraries (ShutdownStatusTest PRIVATE wxWidgets::CORE mulecommon)
	add_test (NAME ShutdownStatusTest COMMAND ShutdownStatusTest)
	set_tests_properties (ShutdownStatusTest PROPERTIES SKIP_RETURN_CODE 77)
endif()

# Exercise production consensus with explicit, fail-fast application stubs.
add_executable (AICHSearchResultTest
	AICHSearchResultTest.cpp
	AICHSearchResultStubs.cpp
	${CMAKE_SOURCE_DIR}/src/KadAICHVotes.cpp
	${CMAKE_SOURCE_DIR}/src/RandomFunctions.cpp
	${CMAKE_SOURCE_DIR}/src/AbstractFile.cpp
	${CMAKE_SOURCE_DIR}/src/SearchFile.cpp
	${CMAKE_SOURCE_DIR}/src/MemFile.cpp
	${CMAKE_SOURCE_DIR}/src/LoggerConsole.cpp
	${CMAKE_SOURCE_DIR}/src/Tag.cpp
	${CMAKE_SOURCE_DIR}/src/kademlia/utils/UInt128.cpp
	${CMAKE_SOURCE_DIR}/src/CFile.cpp
	${CMAKE_SOURCE_DIR}/src/SafeFile.cpp
	${CMAKE_SOURCE_DIR}/src/SHA.cpp
	${CMAKE_SOURCE_DIR}/src/OtherFunctions.cpp
	${CMAKE_SOURCE_DIR}/src/SHAHashSet.cpp
	${CMAKE_SOURCE_DIR}/src/kademlia/kademlia/AICHHashList.cpp
)
target_compile_definitions (AICHSearchResultTest PRIVATE AMULE_DAEMON)
# muleunit exports MULEUNIT; undo it here to exercise ownerless consensus with
# real logging expressions (including in Debug builds).
if (MSVC)
	target_compile_options (AICHSearchResultTest PRIVATE /UMULEUNIT)
else()
	target_compile_options (AICHSearchResultTest PRIVATE -UMULEUNIT)
endif()
target_include_directories (AICHSearchResultTest PRIVATE
	${CMAKE_BINARY_DIR} ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/src/include
	${CMAKE_SOURCE_DIR}/src/libs ${CMAKE_BINARY_DIR}/src/libs
	${CMAKE_BINARY_DIR}/src/libs/ec/cpp
)
add_application_test_stubs (AICHSearchResultTest)
target_link_libraries (AICHSearchResultTest muleunit mulecommon wxWidgets::BASE CRYPTOPP::CRYPTOPP)
add_test (NAME AICHSearchResultTest COMMAND AICHSearchResultTest)

add_executable (OfferFilesPolicyTest
	OfferFilesPolicyTest.cpp
	${CMAKE_SOURCE_DIR}/src/OfferFilesPolicy.cpp
	${CMAKE_SOURCE_DIR}/src/SafeFile.cpp
	${CMAKE_SOURCE_DIR}/src/MemFile.cpp
	${CMAKE_SOURCE_DIR}/src/Tag.cpp
)
target_include_directories (OfferFilesPolicyTest PRIVATE
	${CMAKE_BINARY_DIR} ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/src/include
)
target_link_libraries (OfferFilesPolicyTest muleunit mulecommon)
add_test (NAME OfferFilesPolicyTest COMMAND OfferFilesPolicyTest)

if (ENABLE_INTEGRATION_TESTS AND BUILD_DAEMON AND UNIX AND NOT APPLE AND Python3_Interpreter_FOUND)
	add_test (NAME OfferFilesLiveLimitsTest
		COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/OfferFilesLiveLimitsTest.py
			$<TARGET_FILE:amuled>)
	set_tests_properties (OfferFilesLiveLimitsTest PROPERTIES LABELS "integration")
endif ()

# External interoperability is opt-in and uses only a loopback server built from
# the documented release. Do not download or connect to a public server in CTest.
set (OFFERFILES_INTEROP_SERVER "" CACHE FILEPATH "ed2k-server v0.9.85 binary for local OFFERFILES interoperability")
if (ENABLE_INTEGRATION_TESTS AND BUILD_DAEMON AND OFFERFILES_INTEROP_SERVER)
	find_package (Python3 REQUIRED COMPONENTS Interpreter)
	add_test (NAME OfferFilesInteropTest
		COMMAND ${Python3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/OfferFilesInteropTest.py
			$<TARGET_FILE:amuled> ${OFFERFILES_INTEROP_SERVER}
	)
	set_tests_properties (OfferFilesInteropTest PROPERTIES LABELS "integration")
endif()

add_executable (ContactDistributionTest ContactDistributionTest.cpp)
add_test (NAME ContactDistributionTest COMMAND ContactDistributionTest)
target_include_directories (ContactDistributionTest PRIVATE ${CMAKE_BINARY_DIR} ${CMAKE_SOURCE_DIR}/src)
target_link_libraries (ContactDistributionTest muleunit mulecommon)

if (TARGET wxWidgets::CORE)
	add_executable (KadHistogramRenderTest KadHistogramRenderTest.cpp)
	if (WIN32)
		target_sources (KadHistogramRenderTest PRIVATE DialogLayoutTest.rc)
	endif()
	target_include_directories (KadHistogramRenderTest PRIVATE ${CMAKE_SOURCE_DIR}/src)
	target_link_libraries (KadHistogramRenderTest PRIVATE wxWidgets::CORE)
	add_test (NAME KadHistogramRenderTest COMMAND KadHistogramRenderTest)
	set_tests_properties (KadHistogramRenderTest PROPERTIES SKIP_RETURN_CODE 77)
endif()

add_executable (LookupTraceTest
	LookupTraceTest.cpp
)
add_test (NAME LookupTraceTest COMMAND LookupTraceTest)
target_include_directories (LookupTraceTest PRIVATE ${CMAKE_BINARY_DIR} ${CMAKE_SOURCE_DIR}/src)
target_link_libraries (LookupTraceTest muleunit mulecommon)

add_executable (LookupDiagnosticsTest
	LookupDiagnosticsTest.cpp
	${CMAKE_SOURCE_DIR}/src/kademlia/utils/LookupDiagnostics.cpp
	${CMAKE_SOURCE_DIR}/src/kademlia/utils/LookupDiagnosticsSnapshot.cpp
	${CMAKE_SOURCE_DIR}/src/kademlia/utils/LookupDiagnosticsEC.cpp
	${CMAKE_SOURCE_DIR}/src/LoggerConsole.cpp
)
add_test (NAME LookupDiagnosticsTest COMMAND LookupDiagnosticsTest)
target_include_directories (LookupDiagnosticsTest PRIVATE
	${CMAKE_BINARY_DIR} ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/src/include)
target_link_libraries (LookupDiagnosticsTest muleunit ec muleappcommon mulecommon)

if (TARGET wxWidgets::CORE)
	add_executable (KadLookupViewTest
		KadLookupViewTest.cpp
		${CMAKE_SOURCE_DIR}/src/kademlia/utils/LookupDiagnosticsEC.cpp
		${CMAKE_SOURCE_DIR}/src/kademlia/utils/LookupDiagnostics.cpp
		${CMAKE_SOURCE_DIR}/src/kademlia/utils/LookupDiagnosticsSnapshot.cpp
		# EC Debug logging needs the same standalone logger as the other EC tests.
		${CMAKE_SOURCE_DIR}/src/LoggerConsole.cpp
	)
	if (WIN32)
		target_sources (KadLookupViewTest PRIVATE DialogLayoutTest.rc)
	endif()
	target_compile_definitions (KadLookupViewTest PRIVATE CLIENT_GUI)
	target_include_directories (KadLookupViewTest PRIVATE
		${CMAKE_SOURCE_DIR}/src/libs ${CMAKE_BINARY_DIR}
		${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/src/include)
	target_link_libraries (KadLookupViewTest PRIVATE ec mulecommon wxWidgets::CORE)
	add_test (NAME KadLookupViewTest COMMAND KadLookupViewTest)
	set_tests_properties (KadLookupViewTest PROPERTIES SKIP_RETURN_CODE 77)
endif()

find_package (Threads REQUIRED)
add_executable (BackgroundLoadTest BackgroundLoadTest.cpp)
add_test (NAME BackgroundLoadTest COMMAND BackgroundLoadTest)
target_include_directories (BackgroundLoadTest PRIVATE ${CMAKE_BINARY_DIR} ${CMAKE_SOURCE_DIR}/src)
target_link_libraries (BackgroundLoadTest muleunit mulecommon Threads::Threads)

add_executable (IndexedLoadTest
	IndexedLoadTest.cpp
	${CMAKE_SOURCE_DIR}/src/kademlia/kademlia/Indexed.cpp
	${CMAKE_SOURCE_DIR}/src/kademlia/kademlia/Entry.cpp
	${CMAKE_SOURCE_DIR}/src/kademlia/kademlia/AICHHashList.cpp
	${CMAKE_SOURCE_DIR}/src/kademlia/utils/UInt128.cpp
	${CMAKE_SOURCE_DIR}/src/GetTickCount.cpp
	${CMAKE_SOURCE_DIR}/src/LoggerConsole.cpp
	KadPrefsStub.cpp
)
add_test (NAME IndexedLoadTest COMMAND IndexedLoadTest)
target_include_directories (IndexedLoadTest PRIVATE ${CMAKE_BINARY_DIR} ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/src/include)
target_link_libraries (IndexedLoadTest muleunit muleappcommon mulecommon Threads::Threads)

# A macOS .app player is a folder; the preview check must still accept it.
add_executable (AppBundleTest AppBundleTest.cpp)
add_test (NAME AppBundleTest COMMAND AppBundleTest)
target_include_directories (AppBundleTest PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries (AppBundleTest muleunit mulecommon wxWidgets::BASE)

# Backspace is the main delete key on macOS; the lists must take it like Delete.
add_executable (ListRemoveKeyTest ListRemoveKeyTest.cpp)
add_test (NAME ListRemoveKeyTest COMMAND ListRemoveKeyTest)
target_include_directories (ListRemoveKeyTest PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries (ListRemoveKeyTest muleunit mulecommon wxWidgets::BASE)

# Event values are untrusted: verify they cannot become additional arguments or
# shell syntax when passed as positional parameters to a configured shell.
add_executable (UserEventCommandTest
	UserEventCommandTest.cpp
	${CMAKE_SOURCE_DIR}/src/ExternalCommand.cpp
	${CMAKE_SOURCE_DIR}/src/AppImageEnv.cpp
	${CMAKE_SOURCE_DIR}/src/TerminationProcess.cpp
	${CMAKE_SOURCE_DIR}/src/LoggerConsole.cpp
)
add_test (NAME UserEventCommandTest COMMAND UserEventCommandTest)
target_include_directories (UserEventCommandTest PRIVATE
	${CMAKE_BINARY_DIR} ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/src/include
)
target_link_libraries (UserEventCommandTest muleunit mulecommon wxWidgets::BASE)

if (WIN32)
	target_link_libraries (UserEventCommandTest shell32)
endif()

# EC session baselines suppress completion commands during initial sync/reconnect.
add_executable (RemoteDownloadEventsTest RemoteDownloadEventsTest.cpp)
add_test (NAME RemoteDownloadEventsTest COMMAND RemoteDownloadEventsTest)
target_include_directories (RemoteDownloadEventsTest PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries (RemoteDownloadEventsTest muleunit mulecommon)

add_executable (A4AFSourcesTest A4AFSourcesTest.cpp)
add_test (NAME A4AFSourcesTest COMMAND A4AFSourcesTest)
target_include_directories (A4AFSourcesTest PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries (A4AFSourcesTest muleunit mulecommon)

# Download block reservations: no peer objects or network state.
add_executable (BlockReservationTest BlockReservationTest.cpp)
target_include_directories (BlockReservationTest PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries (BlockReservationTest muleunit mulecommon)
add_test (NAME BlockReservationTest COMMAND BlockReservationTest)

add_executable (PartMetNumbersTest PartMetNumbersTest.cpp)
target_include_directories (PartMetNumbersTest PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries (PartMetNumbersTest muleunit mulecommon)
add_test (NAME PartMetNumbersTest COMMAND PartMetNumbersTest)

add_executable (DiskSpaceResumeBudgetTest DiskSpaceResumeBudgetTest.cpp)
target_include_directories (DiskSpaceResumeBudgetTest PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries (DiskSpaceResumeBudgetTest muleunit mulecommon)
add_test (NAME DiskSpaceResumeBudgetTest COMMAND DiskSpaceResumeBudgetTest)

add_executable (GeoIPUpdateScheduleTest GeoIPUpdateScheduleTest.cpp)
target_include_directories (GeoIPUpdateScheduleTest PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries (GeoIPUpdateScheduleTest muleunit mulecommon)
add_test (NAME GeoIPUpdateScheduleTest COMMAND GeoIPUpdateScheduleTest)

if (ENABLE_IP2COUNTRY)
	add_executable (MaxMindDBUpdateTest
		MaxMindDBUpdateTest.cpp
		${CMAKE_SOURCE_DIR}/src/geoip/MaxMindDBDatabase.cpp
		${CMAKE_SOURCE_DIR}/src/LoggerConsole.cpp
	)
	target_include_directories (MaxMindDBUpdateTest PRIVATE
		${CMAKE_BINARY_DIR} ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/src/include
	)
	target_link_libraries (MaxMindDBUpdateTest muleunit mulecommon MaxMindDB::Shared)
	add_test (NAME MaxMindDBUpdateTest COMMAND MaxMindDBUpdateTest)
endif()

# Run the production query parser and packet writer without starting the application.
# Link only the packet writer so no network/application stubs or linker stripping is needed.
add_executable (SearchPacketTest
	SearchPacketTest.cpp
	SearchMetadataPacketTest.cpp
	${CMAKE_SOURCE_DIR}/src/SearchPacket.cpp
	${CMAKE_SOURCE_DIR}/src/Parser.cpp
	${CMAKE_SOURCE_DIR}/src/Scanner.cpp
	${CMAKE_SOURCE_DIR}/src/MemFile.cpp
	${CMAKE_SOURCE_DIR}/src/SafeFile.cpp
	${CMAKE_SOURCE_DIR}/src/Tag.cpp
	${CMAKE_SOURCE_DIR}/src/LoggerConsole.cpp
)
target_compile_definitions (SearchPacketTest PRIVATE AMULE_DAEMON)
target_include_directories (SearchPacketTest PRIVATE
	${CMAKE_BINARY_DIR} ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/src/include
	${CMAKE_SOURCE_DIR}/src/libs ${CMAKE_BINARY_DIR}/src/libs
	${CMAKE_BINARY_DIR}/src/libs/ec/cpp
)
target_link_libraries (SearchPacketTest PRIVATE muleunit mulecommon)
if (ENABLE_NLS AND Intl_FOUND)
	target_include_directories (SearchPacketTest PRIVATE ${Intl_INCLUDE_DIRS})
	target_link_libraries (SearchPacketTest PRIVATE ${Intl_LIBRARIES})
endif()
add_test (NAME SearchPacketTest COMMAND SearchPacketTest)

# Retry scheduling for the core-supervised API child.
add_executable (AmuleApiRestartTest AmuleApiRestartTest.cpp)
add_test (NAME AmuleApiRestartTest COMMAND AmuleApiRestartTest)
target_include_directories (AmuleApiRestartTest PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries (AmuleApiRestartTest muleunit mulecommon)

# Pipe draining and process-observer lifetime without starting the application.
add_executable (AmuleApiProcessTest
	AmuleApiProcessTest.cpp
	${CMAKE_SOURCE_DIR}/src/TerminationProcessAmuleApi.cpp
	${CMAKE_SOURCE_DIR}/src/TerminationProcess.cpp
	${CMAKE_SOURCE_DIR}/src/LoggerConsole.cpp
)
add_application_test_stubs (AmuleApiProcessTest)
target_compile_definitions (AmuleApiProcessTest PRIVATE AMULE_DAEMON wxUSE_GUI=0)
target_include_directories (AmuleApiProcessTest PRIVATE
	${CMAKE_BINARY_DIR} ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/src/include
)
target_link_libraries (AmuleApiProcessTest muleunit mulecommon wxWidgets::BASE)
add_test (NAME AmuleApiProcessTest COMMAND AmuleApiProcessTest)

# Disposable files, offline daemon, and real EC/REST deletion including unlink failure.
if (ENABLE_INTEGRATION_TESTS AND BUILD_DAEMON AND BUILD_AMULEAPI AND UNIX AND NOT APPLE)
	find_package (Python3 QUIET COMPONENTS Interpreter)
	if (Python3_Interpreter_FOUND)
		add_test (NAME SharedMembershipIntegrationTest
			COMMAND ${Python3_EXECUTABLE}
				${CMAKE_CURRENT_SOURCE_DIR}/SharedMembershipIntegrationTest.py
				$<TARGET_FILE:amuled> $<TARGET_FILE:amuleapi>
		)
		set_tests_properties (SharedMembershipIntegrationTest PROPERTIES LABELS "integration")
		add_test (NAME RatingRangeIntegrationTest
			COMMAND ${Python3_EXECUTABLE}
				${CMAKE_CURRENT_SOURCE_DIR}/RatingRangeIntegrationTest.py
				$<TARGET_FILE:amuled> $<TARGET_FILE:amuleapi>
		)
		set_tests_properties (RatingRangeIntegrationTest PROPERTIES LABELS "integration")
		add_test (NAME PagedFirstUpdateIntegrationTest
			COMMAND ${Python3_EXECUTABLE} -u
				${CMAKE_CURRENT_SOURCE_DIR}/PagedFirstUpdateIntegrationTest.py
				$<TARGET_FILE:amuled> $<TARGET_FILE:amuleapi>
		)
		set_tests_properties (PagedFirstUpdateIntegrationTest PROPERTIES LABELS "integration")
		add_test (NAME CompletedFileDeleteIntegrationTest
			COMMAND ${Python3_EXECUTABLE}
				${CMAKE_CURRENT_SOURCE_DIR}/CompletedFileDeleteIntegrationTest.py
				$<TARGET_FILE:amuled> $<TARGET_FILE:amuleapi>
		)
		set_tests_properties (CompletedFileDeleteIntegrationTest PROPERTIES SKIP_RETURN_CODE 77 LABELS "integration")
		add_test (NAME HashingCancelIntegrationTest
			COMMAND ${Python3_EXECUTABLE}
				${CMAKE_CURRENT_SOURCE_DIR}/HashingCancelIntegrationTest.py
				$<TARGET_FILE:amuled> $<TARGET_FILE:amuleapi>
		)
		set_tests_properties (HashingCancelIntegrationTest PROPERTIES LABELS "integration")
		add_test (NAME CompletedFileDeleteCapabilityTest
			COMMAND ${Python3_EXECUTABLE}
				${CMAKE_CURRENT_SOURCE_DIR}/CompletedFileDeleteCapabilityTest.py
				$<TARGET_FILE:amuleapi>
		)
		set_tests_properties (CompletedFileDeleteCapabilityTest PROPERTIES LABELS "integration")
		add_test (NAME ClientBanCapabilityTest
			COMMAND ${Python3_EXECUTABLE}
				${CMAKE_CURRENT_SOURCE_DIR}/ClientBanCapabilityTest.py
				$<TARGET_FILE:amuleapi>
		)
		set_tests_properties (ClientBanCapabilityTest PROPERTIES LABELS "integration")
	endif ()
endif ()

find_program (AMULE_TEST_NODE_EXECUTABLE NAMES node nodejs)
if (AMULE_TEST_NODE_EXECUTABLE)
	add_test (NAME ClientSoftwareTest
		COMMAND ${AMULE_TEST_NODE_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/ClientSoftwareTest.mjs)
	add_test (NAME DownloadDeleteTest
		COMMAND ${AMULE_TEST_NODE_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/DownloadDeleteTest.mjs)
	add_test (NAME MagnetLinkTest
		COMMAND ${AMULE_TEST_NODE_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/MagnetLinkTest.mjs)
endif ()

# Obfuscation cipher wire compatibility, using the production buffer and cipher.
add_executable (RC4Test
	RC4Test.cpp
	${CMAKE_SOURCE_DIR}/src/RC4Encrypt.cpp
	${CMAKE_SOURCE_DIR}/src/MemFile.cpp
	${CMAKE_SOURCE_DIR}/src/SafeFile.cpp
	${CMAKE_SOURCE_DIR}/src/Tag.cpp
)
target_include_directories (RC4Test PRIVATE
	${CMAKE_BINARY_DIR} ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/src/include)
target_link_libraries (RC4Test muleunit mulecommon CRYPTOPP::CRYPTOPP)
add_test (NAME RC4Test COMMAND RC4Test)

# Password setup is offline: no daemon, HTTP listener or public network access.
if (BUILD_AMULEAPI AND Python3_Interpreter_FOUND)
	add_test (NAME AmuleApiPasswordInputTest
		COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/AmuleApiPasswordInputTest.py
			$<TARGET_FILE:amuleapi>
	)
	# 60 s lane. Exercises setup and native terminal input.
	set_tests_properties (AmuleApiPasswordInputTest PROPERTIES LABELS "slow")
endif ()

if (ENABLE_INTEGRATION_TESTS AND BUILD_DAEMON AND BUILD_AMULEAPI AND Python3_Interpreter_FOUND)
	if (CMAKE_SYSTEM_NAME STREQUAL "Linux")
		add_test (NAME NetworkPreferencesIntegrationTest
			COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/NetworkPreferencesIntegrationTest.py
				$<TARGET_FILE:amuled> $<TARGET_FILE:amuleapi>
		)
		set_tests_properties (NetworkPreferencesIntegrationTest PROPERTIES LABELS "integration")
	endif ()
	add_test (NAME AmuleApiAuthBypassIntegrationTest
		COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/AmuleApiAuthBypassIntegrationTest.py
			$<TARGET_FILE:amuled> $<TARGET_FILE:amuleapi>
	)
	set_tests_properties (AmuleApiAuthBypassIntegrationTest PROPERTIES LABELS "integration")
	add_test (NAME AmuleApiEcPasswordIntegrationTest
		COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/AmuleApiEcPasswordIntegrationTest.py
			$<TARGET_FILE:amuled> $<TARGET_FILE:amuleapi>
	)
	set_tests_properties (AmuleApiEcPasswordIntegrationTest PROPERTIES LABELS "integration")
	add_test (NAME WriteBufferPreferencesIntegrationTest
		COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/WriteBufferPreferencesIntegrationTest.py
			$<TARGET_FILE:amuleapi>)
	set_tests_properties (WriteBufferPreferencesIntegrationTest PROPERTIES LABELS "integration" TIMEOUT 60)
	add_test (NAME DebugSettingsIntegrationTest
		COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/DebugSettingsIntegrationTest.py
			$<TARGET_FILE:amuled> $<TARGET_FILE:amuleapi>)
	set_tests_properties (DebugSettingsIntegrationTest PROPERTIES LABELS "integration")
endif ()

# Download diagnostics must never expose URL credentials to log/status readers.
add_executable (DownloadUrlTest DownloadUrlTest.cpp)
target_include_directories (DownloadUrlTest PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries (DownloadUrlTest muleunit mulecommon)
add_test (NAME DownloadUrlTest COMMAND DownloadUrlTest)

if (ENABLE_INTEGRATION_TESTS AND ENABLE_IP2COUNTRY AND BUILD_DAEMON AND BUILD_AMULEAPI AND UNIX AND NOT APPLE)
	find_package (Python3 QUIET COMPONENTS Interpreter)
	if (Python3_Interpreter_FOUND)
		add_test (NAME UpdateUrlPrivacyTest
			COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/UpdateUrlPrivacyTest.py
				$<TARGET_FILE:amuled> $<TARGET_FILE:amuleapi>)
	endif ()
endif ()

add_executable (ECAsyncProbe ECAsyncProbe.cpp ${CMAKE_SOURCE_DIR}/src/LoggerConsole.cpp ${CMAKE_SOURCE_DIR}/src/NetworkFunctions.cpp)
target_include_directories (ECAsyncProbe PRIVATE ${CMAKE_BINARY_DIR} ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/src/include ${CMAKE_SOURCE_DIR}/src/libs ${CMAKE_SOURCE_DIR}/src/libs/ec/cpp)
target_link_libraries (ECAsyncProbe PRIVATE ec mulesocket mulecommon)

if (ENABLE_INTEGRATION_TESTS AND BUILD_DAEMON AND BUILD_AMULECMD AND Python3_Interpreter_FOUND)
	add_test (NAME ECSRPIntegrationTest COMMAND ${Python3_EXECUTABLE}
		${CMAKE_CURRENT_SOURCE_DIR}/ECSRPIntegrationTest.py
		$<TARGET_FILE:amuled> $<TARGET_FILE:amulecmd> $<TARGET_FILE:ECAsyncProbe>)
	set_tests_properties (ECSRPIntegrationTest PROPERTIES SKIP_RETURN_CODE 77 LABELS "integration")
endif()

if (ENABLE_INTEGRATION_TESTS AND BUILD_DAEMON AND BUILD_AMULEAPI AND Python3_Interpreter_FOUND AND UNIX)
	add_test (NAME ECSRPApiIntegrationTest COMMAND ${Python3_EXECUTABLE}
		${CMAKE_CURRENT_SOURCE_DIR}/ECSRPApiIntegrationTest.py
		$<TARGET_FILE:amuled> $<TARGET_FILE:amuleapi>)
	set_tests_properties (ECSRPApiIntegrationTest PROPERTIES SKIP_RETURN_CODE 77 LABELS "integration")
endif()

if (BUILD_MONOLITHIC OR BUILD_REMOTEGUI)
	add_executable (WindowGeometryTest WindowGeometryTest.cpp)
	target_include_directories (WindowGeometryTest PRIVATE ${CMAKE_SOURCE_DIR}/src)
	target_link_libraries (WindowGeometryTest muleunit mulecommon wxWidgets::CORE)
	add_test (NAME WindowGeometryTest COMMAND WindowGeometryTest)
endif ()

add_executable (BandwidthRateConversionTest BandwidthRateConversionTest.cpp)
target_include_directories (BandwidthRateConversionTest PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries (BandwidthRateConversionTest muleunit mulecommon)
add_test (NAME BandwidthRateConversionTest COMMAND BandwidthRateConversionTest)

# Exercise the localized text path shared by calculator previews and OK.
if (TARGET wxWidgets::CORE)
	add_executable (BandwidthRateInputTest BandwidthRateInputTest.cpp)
	if (WIN32)
		target_sources (BandwidthRateInputTest PRIVATE DialogLayoutTest.rc)
	endif()
	target_include_directories (BandwidthRateInputTest PRIVATE ${CMAKE_SOURCE_DIR}/src)
	target_link_libraries (BandwidthRateInputTest PRIVATE wxWidgets::CORE)
	add_test (NAME BandwidthRateInputEnglishTest COMMAND BandwidthRateInputTest en)
	add_test (NAME BandwidthRateInputItalianTest COMMAND BandwidthRateInputTest it)
	set_tests_properties (BandwidthRateInputEnglishTest BandwidthRateInputItalianTest
		PROPERTIES SKIP_RETURN_CODE 77)
endif()

# Real OS calls, so it must stay registered on every platform.
add_executable (ProcessUsageTest ProcessUsageTest.cpp)
add_test (NAME ProcessUsageTest COMMAND ProcessUsageTest)
target_link_libraries (ProcessUsageTest muleunit mulecommon)

# Prometheus serializer and successful-tick publication, without a daemon or EC.
add_executable (MetricsTest
	MetricsTest.cpp
	${CMAKE_SOURCE_DIR}/src/webapi/Metrics.cpp
	${CMAKE_SOURCE_DIR}/src/webapi/State.cpp
)
add_test (NAME MetricsTest COMMAND MetricsTest)
target_include_directories (MetricsTest PRIVATE ${CMAKE_SOURCE_DIR}/src/webapi)
target_link_libraries (MetricsTest muleunit mulecommon)

if (ENABLE_INTEGRATION_TESTS AND BUILD_DAEMON AND BUILD_AMULEAPI AND Python3_Interpreter_FOUND AND UNIX)
	add_test (NAME MetricsIntegrationTest
		COMMAND ${Python3_EXECUTABLE} -u ${CMAKE_CURRENT_SOURCE_DIR}/MetricsIntegrationTest.py
			$<TARGET_FILE:amuled> $<TARGET_FILE:amuleapi>)
	set_tests_properties (MetricsIntegrationTest PROPERTIES LABELS "integration")
	# A refresh that fails behind a paused daemon must not empty the cached lists.
	add_test (NAME RefreshBacklogIntegrationTest
		COMMAND ${Python3_EXECUTABLE} -u ${CMAKE_CURRENT_SOURCE_DIR}/RefreshBacklogIntegrationTest.py
			$<TARGET_FILE:amuled> $<TARGET_FILE:amuleapi>)
	set_tests_properties (RefreshBacklogIntegrationTest PROPERTIES LABELS "integration")
endif ()

# Selection identities remain valid values when the underlying download is removed.
add_executable (DownloadCommandTest DownloadCommandTest.cpp)
add_test (NAME DownloadCommandTest COMMAND DownloadCommandTest)
target_include_directories (DownloadCommandTest PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries (DownloadCommandTest muleunit mulecommon)

add_executable (WriteBufferBudgetTest WriteBufferBudgetTest.cpp)
add_test (NAME WriteBufferBudgetTest COMMAND WriteBufferBudgetTest)
target_include_directories (WriteBufferBudgetTest PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries (WriteBufferBudgetTest muleunit mulecommon)

if (BUILD_DAEMON AND ENABLE_INTEGRATION_TESTS AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
	add_library (WriteBufferStall SHARED WriteBufferStall.cpp)
	target_link_libraries (WriteBufferStall PRIVATE ${CMAKE_DL_LIBS})
	add_test (NAME CancelWhileWritingIntegrationTest
		COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/CancelWhileWritingIntegrationTest.py
			$<TARGET_FILE:amuled> $<TARGET_FILE:WriteBufferStall>)
	set_tests_properties (CancelWhileWritingIntegrationTest PROPERTIES LABELS "integration")
	add_test (NAME WriteBackpressureIntegrationTest
		COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/WriteBackpressureIntegrationTest.py
			$<TARGET_FILE:amuled> $<TARGET_FILE:WriteBufferStall>)
	set_tests_properties (WriteBackpressureIntegrationTest PROPERTIES TIMEOUT 90 RUN_SERIAL TRUE)
	add_test (NAME PartFileLostDataIntegrationTest
		COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/PartFileLostDataIntegrationTest.py
			$<TARGET_FILE:amuled> $<TARGET_FILE:WriteBufferStall>)
	set_tests_properties (PartFileLostDataIntegrationTest PROPERTIES LABELS "integration")
endif ()

# Production Kad policies with deterministic clocks.
add_executable (KadPacketTrackingTest
	KadPacketTrackingTest.cpp
	${CMAKE_SOURCE_DIR}/src/kademlia/net/PacketTracking.cpp
	${CMAKE_SOURCE_DIR}/src/kademlia/utils/UInt128.cpp
	${CMAKE_SOURCE_DIR}/src/LoggerConsole.cpp
)
target_include_directories (KadPacketTrackingTest PRIVATE
	${CMAKE_BINARY_DIR} ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/src/include)
target_link_libraries (KadPacketTrackingTest muleunit mulecommon)
add_test (NAME KadPacketTrackingTest COMMAND KadPacketTrackingTest)

# Native replacement must release the AICH reader first, especially on Windows.
if (ENABLE_INTEGRATION_TESTS AND BUILD_DAEMON AND Python3_Interpreter_FOUND)
	add_test (NAME AICHPruneIntegrationTest
		COMMAND ${Python3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/AICHPruneIntegrationTest.py $<TARGET_FILE:amuled>)
	set_tests_properties (AICHPruneIntegrationTest PROPERTIES SKIP_RETURN_CODE 77 LABELS "integration")
	add_test (NAME FullDiskIntegrationTest
		COMMAND ${Python3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/FullDiskIntegrationTest.py $<TARGET_FILE:amuled>)
	set_tests_properties (FullDiskIntegrationTest PROPERTIES SKIP_RETURN_CODE 77 LABELS "integration")
endif ()

add_executable (ECSRPTest ECSRPTest.cpp ${CMAKE_SOURCE_DIR}/src/LoggerConsole.cpp)
target_include_directories (ECSRPTest PRIVATE ${CMAKE_SOURCE_DIR}/src/libs ${CMAKE_BINARY_DIR}/src/libs ${CMAKE_BINARY_DIR} ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/src/include ${CMAKE_SOURCE_DIR}/src/libs/ec/cpp)
target_link_libraries (ECSRPTest PRIVATE ec mulecommon)
add_test (NAME ECSRPTest COMMAND ECSRPTest)

add_executable (ECSRPConfigTest ECSRPConfigTest.cpp ${CMAKE_SOURCE_DIR}/src/LoggerConsole.cpp)
target_include_directories (ECSRPConfigTest PRIVATE ${CMAKE_SOURCE_DIR}/src/libs ${CMAKE_BINARY_DIR}/src/libs ${CMAKE_BINARY_DIR} ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/src/include ${CMAKE_SOURCE_DIR}/src/libs/ec/cpp)
target_link_libraries (ECSRPConfigTest PRIVATE ec mulecommon)
add_test (NAME ECSRPConfigTest COMMAND ECSRPConfigTest)
set_tests_properties (ECSRPConfigTest PROPERTIES LABELS "slow")

# ECWire exits 77 when Python cryptography is unavailable. Preserve that skip
# through every fixture that imports its EC helper, including indirect imports.
foreach (ec_wire_test IN ITEMS
	AllSearchClientCapabilityTest
	AllSearchIntegrationTest
	AmuleApiAuthBypassIntegrationTest
	AmuleApiEcPasswordIntegrationTest
	AmuleApiPortRetryIntegrationTest
	AmuleApiRestartIntegrationTest
	AmulecmdShutdownTest
	CallbackCooldownIntegrationTest
	CancelCompletedIntegrationTest
	CancelWhileWritingIntegrationTest
	CategoryFolderSeparatorIntegrationTest
	CategoryIndexWidthIntegrationTest
	CategoryLimitIntegrationTest
	CategorySaveIntegrationTest
	CategoryTagECTest
	ChatCaptchaIntegrationTest
	ChatSpamFilterIntegrationTest
	ClientBanCapabilityTest
	ClientBanIntegrationTest
	ClientBanLifetimeIntegrationTest
	CompletedFileDeleteCapabilityTest
	CompletedFileDeleteIntegrationTest
	DebugSettingsIntegrationTest
	DisplayRatesIntegrationTest
	DotZeroPeerIntegrationTest
	DownloadDisplayRatesIntegrationTest
	DownloadLimitHelloIntegrationTest
	DownloadPathIndexIntegrationTest
	ECAeadTagTypeIntegrationTest
	ECGetUpdateDetailIntegrationTest
	ECSRPApiIntegrationTest
	ECSRPIntegrationTest
	ED2KLinkIntegrationTest
	ED2KLinksAlertGuiIntegrationTest
	GlobalSearchSilentServerIntegrationTest
	GlobalSearchSizeLimitIntegrationTest
	GlobalSourceRequestIntegrationTest
	HashingCancelIntegrationTest
	HashsetAnswerIntegrationTest
	HeldConnectIntegrationTest
	HelloAnswerIdChangeIntegrationTest
	IntegrationFixtureUnitTest
	IPv6AddressChangeIntegrationTest
	IPv6AdvertisingStateIntegrationTest
	IPv6PinholeLossIntegrationTest
	KadBuddyLifecycleIntegrationTest
	KadDistributionECTest
	KadRendezvousRequesterIntegrationTest
	KadIndexLifecycleECTest
	KadKeywordLimitsECTest
	KadLanModeIntegrationTest
	KadLookupECTest
	KadNodeProtectionIntegrationTest
	KadPacketValidationIntegrationTest
	KadPopulatedDistributionECTest
	KadPopulatedLookupECTest
	KadReceiverKeyLogIntegrationTest
	KadSourceBuddyIdIntegrationTest
	KadSourceNatTransportsIntegrationTest
	KadSourceOwnAddressIntegrationTest
	KadSourceTagsECTest
	KnownHistoryIntegrationTest
	KnownMetKadAckIntegrationTest
	LogfilePathIntegrationTest
	LoggerRuntimeIntegrationTest
	LoggingFormatIntegrationTest
	LowIdHolePunchFailIntegrationTest
	LowIdHolePunchLimitIntegrationTest
	MediaProbeUnavailableTest
	MetricsIntegrationTest
	NetworkPreferencesIntegrationTest
	OfferFilesLiveLimitsTest
	PacketReceiveIntegrationTest
	PagedFirstUpdateIntegrationTest
	PartFileLostDataIntegrationTest
	PartialUpdatePollingIntegrationTest
	PublishMetrics-kad2
	PathDefaultsIntegrationTest
	SearchPagesIntegrationTest
	SearchParamsRestoreIntegrationTest
	SearchResultDownloadIntegrationTest
	SearchResultTagsIntegrationTest
	ServerCallbackFailIntegrationTest
	ServerAttemptsIntegrationTest-early_filter
	ServerAttemptsIntegrationTest-login
	ServerAttemptsIntegrationTest-timeout
	ServerFilterReconnectIntegrationTest
	ServerIPv6CallbackIntegrationTest
	ServerKeepaliveIntegrationTest
	ServerListFallbackApiIntegrationTest
	ServerListFallbackIntegrationTest
	ServerListGuiIntegrationTest
	ServerListSourcesIntegrationTest
	ServerLoginRejectedIntegrationTest
	ServerObfuscationPortIntegrationTest
	ServerTrustIntegrationTest
	ShareExcludeDefaultsIntegrationTest
	ShareExclusionLifecycleIntegrationTest
	ShareWatcherGrowingFileIntegrationTest
	ShareWatcherMoveIntegrationTest
	SharedDirFilesIntegrationTest
	SharedFileReverifyIntegrationTest
	SharedListDuringReloadIntegrationTest
	SharedMembershipIntegrationTest
	RatingRangeIntegrationTest
	ShortBlockPacketIntegrationTest
	StartPausedIntegrationTest
	SleepModeDaemonIntegrationTest
	StartInTrayGuiIntegrationTest
	SymlinkShareRootIntegrationTest
	TinyBlockPacketIntegrationTest
	UnwritableTagIntegrationTest
	UpdateUrlPrivacyTest
	UploadDrainTimeoutIntegrationTest
	UploadQueueIPv6IntegrationTest-highid
	UploadQueueIPv6IntegrationTest-lowid
	UploadQueueReaskIntegrationTest
	UploadRefillCompressedIntegrationTest
	UploadRefillIntegrationTest
	UploadSlotLogStateIntegrationTest
	UploadSlotScopeIntegrationTest
	UploadThrottlerWakeIntegrationTest
	WriteBackpressureIntegrationTest
	WriteBufferPreferencesIntegrationTest
)
	if (TEST ${ec_wire_test})
		set_tests_properties (${ec_wire_test} PROPERTIES SKIP_RETURN_CODE 77)
	endif ()
endforeach ()

# A fresh build tree has no timings from an earlier ctest run, so ctest starts tests in the order
# they are added, and a long one that starts last ends the parallel step alone. COST starts these
# first. Each value is the test's seconds on CI. They wait on real Kad and upload timers.
foreach (long_test IN ITEMS
	PublishMetrics-kad2:242
	KadBuddyCallbackRetryIntegrationTest-two:234
	KadBuddyLifecycleIntegrationTest:220
	KadRendezvousRequesterIntegrationTest:203
	KadBuddyPointerResolveIntegrationTest-miss:179
	KadBuddyPointerResolveIntegrationTest-hit:157
	KadBuddyCallbackRetryIntegrationTest-one:157
	KadSourceBuddyIdIntegrationTest:137
	ShareWatcherMoveIntegrationTest:117
	UploadRefillIntegrationTest:117
	UPnPPortMappingIntegrationTest:99
	KadBuddyPointerType7IntegrationTest-pointer:94
	KadBuddyPointerType7IntegrationTest-ip6:94
	OfferFilesLiveLimitsTest:80
	UploadRead-diagnostics-off:77
	LowIdHolePunchFailIntegrationTest:75
	LowIdHolePunchLimitIntegrationTest:75
	UploadDrainTimeoutIntegrationTest:72
	ServerCallbackFailIntegrationTest:70
	UploadRead-diagnostics:61
	KadFirewallCheckIntegrationTest-open:65
	KadCallbackTargetIntegrationTest-quic6_firewalls:70
	KadCallbackTargetIntegrationTest-quic_proxy:70
	KadCallbackTargetIntegrationTest-utp6_firewalls:70
	UdpReaskIntegrationTest-ask:70
	GlobalSourceRequestIntegrationTest:61
	ServerIPv6CallbackIntegrationTest:61
	HeldConnectIntegrationTest:65
	PacketRobustnessIntegrationTest-client:47
	ServerListFallbackIntegrationTest:45
	ServerFilterReconnectIntegrationTest:32
	ServerAttemptsIntegrationTest-timeout:30
	ServerLoginRejectedIntegrationTest:29
	PacketRobustnessIntegrationTest-browse:37
	GlobalSearchSizeLimitIntegrationTest:37
	ShareExclusionLifecycleIntegrationTest:39
	StatusEventsIntegrationTest:38
	UploadEndedIntegrationTest:35
	ServerPortRecheckIntegrationTest-silent:36
	SearchPagesIntegrationTest:89
	CompletedFileDeleteIntegrationTest:29
	SleepModeDaemonIntegrationTest:26
	AmuleApiRestartIntegrationTest:24
	KadSearchIntegrationTest:26
	KadCallbackTargetIntegrationTest-required_again:25
	KadCallbackTargetIntegrationTest-required_late:24
	KadCallbackTargetIntegrationTest-quic6:24
	ClientModHistoryIntegrationTest:24
	KadCallbackTargetIntegrationTest-utp:23
	ChatCaptchaIntegrationTest:23
	SleepInhibitionTest:23
)
	string (REPLACE ":" ";" long_test "${long_test}")
	list (GET long_test 0 long_test_name)
	list (GET long_test 1 long_test_seconds)
	if (TEST ${long_test_name})
		set_tests_properties (${long_test_name} PROPERTIES COST ${long_test_seconds})
	endif ()
endforeach ()
# The server-punch tests, last first. Without a network of its own for each they run one at a time
# (RESOURCE_LOCK private_ipv4_server_punch), so the COST of each is the time left in that chain from
# its start, and the chain starts first.
set (chain_seconds 0)
foreach (chain_test IN ITEMS
	NatTKeepaliveObfuscationIntegrationTest-supported:7
	NatTObfuscationIntegrationTest-unsupported_required:5
	NatTObfuscationIntegrationTest-unsupported:5
	NatCallbackIntegrationTest-udp:8
	NatCallbackIntegrationTest-tcp:7
	NatCallbackIntegrationTest-after_punch:7
	NatCallbackIntegrationTest-require_quic:8
	NatCallbackIntegrationTest-quic_to_utp:9
	NatCallbackIntegrationTest-require_utp:7
	ForeignCallbackIntegrationTest-quic:15
	ForeignCallbackIntegrationTest-quic_moved_port:15
	ForeignCallbackIntegrationTest-utp:15
	ForeignCallbackIntegrationTest-utp_moved_port:15
	NatCallbackIntegrationTest-utp_to_quic:30
	NatCallbackIntegrationTest-late_status:43
	NatCallbackIntegrationTest-late_target_key:14
	NatCallbackIntegrationTest-lost_target_key:16
	NatCallbackIntegrationTest-unanswered_target_ping:64
	NatCallbackIntegrationTest-new_target_ip:34
	NatCallbackIntegrationTest-new_target_ip_twice:52
	UploadCallbackIntegrationTest-punch:63
	UploadCallbackIntegrationTest-buddy:100
	NatTAdmissionIntegrationTest:16
	NatTObfuscationIntegrationTest-supported_dot_zero:11
	NatTObfuscationIntegrationTest-supported_required:11
	NatTObfuscationIntegrationTest-supported:11
	NatTFallbackIntegrationTest-caps_moves_to_quic:8
	NatTFallbackIntegrationTest-utp_refused:8
	NatTFallbackIntegrationTest-quic_to_utp:18
	NatTFallbackIntegrationTest-utp_to_quic:30
	NatTFallbackIntegrationTest-prefers_utp:29
	NatTKeepaliveObfuscationIntegrationTest-required:34
	QuicRebindingIntegrationTest-downloader_moves:34
	QuicRebindingIntegrationTest-uploader_moves:24
	CrossedDialIntegrationTest-mixed:73
	CrossedDialIntegrationTest-quic:88
	CrossedDialIntegrationTest-utp:88
	NatTDialEndIntegrationTest-hole_punch:7
	NatTDialEndIntegrationTest-hello_on_dial:8
	NatTDialEndIntegrationTest-syn_ack_lost:7
	NatTDialEndIntegrationTest-nat_callback:11
	NatTDialEndIntegrationTest-syn_winner:11
	NatTDialEndIntegrationTest-quic_dial:22
	NatTDialEndIntegrationTest-syn_winner_requester:11
	NatTDialEndIntegrationTest-syn_winner_hash:11
	NatTDialEndIntegrationTest-syn_loser:8
	NatTDialEndIntegrationTest-source_hello_on_dial:8
	NatTDialEndIntegrationTest-source_tcp_hello:8
	NatTDialEndIntegrationTest-other_host_hello:8
	NatTDialEndIntegrationTest-source_own_hello:29
	NatTDialEndIntegrationTest-source_answered_dial:8
	NatTDialEndIntegrationTest-source_quic_dial_hello:18
	NatTDialEndIntegrationTest-source_callback_hello:29
	NatTDialEndIntegrationTest-quic_caps_deadline:9
)
	string (REPLACE ":" ";" chain_test "${chain_test}")
	list (GET chain_test 0 chain_test_name)
	list (GET chain_test 1 chain_test_seconds)
	if (TEST ${chain_test_name})
		math (EXPR chain_seconds "${chain_seconds} + ${chain_test_seconds}")
		if (NOT own_network)
			set (chain_test_seconds ${chain_seconds})
		endif ()
		set_tests_properties (${chain_test_name} PROPERTIES COST ${chain_test_seconds})
	endif ()
endforeach ()

add_executable (UploadReadDiagnosticsTest UploadReadDiagnosticsTest.cpp)
add_test (NAME UploadReadDiagnosticsTest COMMAND UploadReadDiagnosticsTest)
target_include_directories (UploadReadDiagnosticsTest PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries (UploadReadDiagnosticsTest muleunit mulecommon)

# Exercise the real wxCas refresh path for connected, stopped and unknown states.
if (BUILD_WXCAS)
	add_executable (WxCasStatsPanelTest
		WxCasStatsPanelTest.cpp
		${CMAKE_SOURCE_DIR}/src/utils/wxCas/src/wxcas.cpp
	)
	if (WIN32)
		target_sources (WxCasStatsPanelTest PRIVATE ${CMAKE_SOURCE_DIR}/src/utils/wxCas/wxcas.rc)
	endif ()
	target_include_directories (WxCasStatsPanelTest PRIVATE
		${CMAKE_SOURCE_DIR}/src/utils/wxCas/src
		${CMAKE_SOURCE_DIR}/src/utils/wxCas)
	target_compile_definitions (WxCasStatsPanelTest PRIVATE WXCAS_NO_MAIN)
	target_link_libraries (WxCasStatsPanelTest PRIVATE wxcas_objects)
	add_test (NAME WxCasStatsPanelTest COMMAND WxCasStatsPanelTest)
	set_tests_properties (WxCasStatsPanelTest PROPERTIES SKIP_RETURN_CODE 77 LABELS "gui")
endif ()

add_muleunit_test (PublishMetricsTest)

# The server UDP socket over IPv6 (status ping only): the send and accept decisions, pure.
add_executable (ServerUDPIPv6Test ServerUDPIPv6Test.cpp ${CMAKE_SOURCE_DIR}/src/NetworkAddress.cpp)
target_include_directories (ServerUDPIPv6Test PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/src/include ${CMAKE_BINARY_DIR})
target_compile_features (ServerUDPIPv6Test PRIVATE cxx_std_17)
target_link_libraries (ServerUDPIPv6Test muleunit mulecommon ${Boost_LIBRARIES})
add_test (NAME ServerUDPIPv6Test COMMAND ServerUDPIPv6Test)

add_executable (IPv6RequesterDialTest IPv6RequesterDialTest.cpp ${CMAKE_SOURCE_DIR}/src/NetworkAddress.cpp)
target_include_directories (IPv6RequesterDialTest PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_BINARY_DIR})
target_compile_features (IPv6RequesterDialTest PRIVATE cxx_std_17)
target_compile_definitions (IPv6RequesterDialTest PRIVATE ENABLE_NAT_TRAVERSAL)
target_link_libraries (IPv6RequesterDialTest muleunit mulecommon ${Boost_LIBRARIES})
add_test (NAME IPv6RequesterDialTest COMMAND IPv6RequesterDialTest)

add_executable (IPv6HandoffTest IPv6HandoffTest.cpp ${CMAKE_SOURCE_DIR}/src/NetworkAddress.cpp)
target_include_directories (IPv6HandoffTest PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_BINARY_DIR})
target_compile_features (IPv6HandoffTest PRIVATE cxx_std_17)
target_compile_definitions (IPv6HandoffTest PRIVATE ENABLE_NAT_TRAVERSAL)
target_link_libraries (IPv6HandoffTest muleunit mulecommon ${Boost_LIBRARIES})
add_test (NAME IPv6HandoffTest COMMAND IPv6HandoffTest)
