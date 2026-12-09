# Pulp frontend for gearmulator.
#
# Included through the upstream hook: configure with
#   -Dgearmulator_EXTRA_FRONTENDS=source/framework/pulp/frontend.cmake
# It builds beside the framework frontend from the same tree (gearmulator_BUILD_JUCEPLUGIN
# can stay on) and compiles upstream files in place, never copies of them.

option(gearmulator_BUILD_PULPPLUGIN "Build the Pulp frontend" ON)

if(NOT gearmulator_BUILD_PULPPLUGIN)
	return()
endif()

set(GM_PULP_DIR ${CMAKE_CURRENT_LIST_DIR})

# The fork's own host tools under tools/pulp (probes, upstream-view and patch checks, build stand-ins): the targets, tests
# and checks that use them are configured only with this on. On by default where the folder exists, off in a tree without
# it, which then configures the plug-ins and their own tests alone.
if(EXISTS ${CMAKE_SOURCE_DIR}/tools/pulp)
	set(_gmPulpHostToolsDefault ON)
else()
	set(_gmPulpHostToolsDefault OFF)
endif()
option(GM_PULP_HOST_TOOLS "Configure the targets and tests that use the fork's tools/pulp" ${_gmPulpHostToolsDefault})
set(GM_PULP_VIEW_DIR ${CMAKE_BINARY_DIR}/pulp/view)

# Upstream's framework-side files get <cmath> through the framework headers. Compiled without framework against libstdc++, several
# (std::round, llround) need it named; it is forced into the Pulp lane's C++ here rather than patched into upstream files.
if(NOT APPLE AND NOT MSVC)
	add_compile_options("$<$<COMPILE_LANGUAGE:CXX>:SHELL:-include cmath>")
elseif(MSVC)
	# upstream files that get <algorithm> through the framework headers (patchmanager/state.cpp calls std::sort)
	add_compile_options("$<$<COMPILE_LANGUAGE:CXX>:/FIalgorithm>")
endif()

# Resources without framework: with the framework tree out of the build, the upstream CMake files that embed skins and data
# still configure, because juce_add_binary_data resolves to gm_pulp_binary_data and the framework plug-in wrappers
# (createJucePlugin) are not needed. Off by default so the original build keeps the original framework's own tool.
include(${GM_PULP_DIR}/cmake/PulpBinaryData.cmake)
option(GM_PULP_NOJUCE_BINARYDATA "Embed resources with gm_pulp_binary_data instead of juce_add_binary_data" OFF)
if(GM_PULP_NOJUCE_BINARYDATA AND NOT gearmulator_BUILD_JUCEPLUGIN)
	function(juce_add_binary_data)
		gm_pulp_binary_data(${ARGV})
	endfunction()
	macro(createJucePlugin)
	endmacro()
	macro(createJucePluginWithFX)
	endmacro()
	include(${CMAKE_SOURCE_DIR}/source/cmake/skins.cmake)
	add_subdirectory(${CMAKE_SOURCE_DIR}/source/framework/juce/jucePluginData ${CMAKE_BINARY_DIR}/source/framework/juce/jucePluginData EXCLUDE_FROM_ALL)
	# each product's resource target (<product>_BinaryData) lives in its framework plug-in folder next to the wrapper call
	foreach(_gmEntry
		"NODALRED2X|source/claudia/n2x/n2xJucePlugin"
		"JE8086|source/ronaldo/je8086/jeJucePlugin"
		"VAVRA|source/waldi/microq/mqJucePlugin"
		"OSIRUS|source/axel/osirusJucePlugin"
		"OSTIRUS|source/axel/osTIrusJucePlugin"
		"XENIA|source/waldi/xt/xtJucePlugin"
		"CANDYVERB|source/ronaldo/candyverb/candyVerbJucePlugin"
		"DIGISPACE|source/ronaldo/digispace/digiSpaceJucePlugin"
		"OL3S|source/ronaldo/ol3s/ol3sJucePlugin"
		"JADE|source/ronaldo/jade/jadeJucePlugin")
		string(REPLACE "|" ";" _gmEntry "${_gmEntry}")
		list(GET _gmEntry 0 _gmSynth)
		list(GET _gmEntry 1 _gmDir)
		if(gearmulator_SYNTH_${_gmSynth} AND EXISTS ${CMAKE_SOURCE_DIR}/${_gmDir}/CMakeLists.txt)
			add_subdirectory(${CMAKE_SOURCE_DIR}/${_gmDir} ${CMAKE_BINARY_DIR}/${_gmDir} EXCLUDE_FROM_ALL)
		endif()
	endforeach()
	# the Triplex-330s: one resource target for each model's folder
	if(gearmulator_SYNTH_SXX330)
		foreach(_m srv330 sde330 sdx330)
			add_subdirectory(${CMAKE_SOURCE_DIR}/source/ronaldo/sxx330/${_m}JucePlugin ${CMAKE_BINARY_DIR}/source/ronaldo/sxx330/${_m}JucePlugin EXCLUDE_FROM_ALL)
		endforeach()
	endif()
endif()

if(gearmulator_BUILD_JUCEPLUGIN AND COMMAND juce_add_binary_data)
	add_subdirectory(${GM_PULP_DIR}/cmake/tests/binaryData ${CMAKE_BINARY_DIR}/pulp/binaryDataEquivalence EXCLUDE_FROM_ALL)
endif()

include(${GM_PULP_DIR}/cmake/PulpRmlUiBackports.cmake)
include(${GM_PULP_DIR}/cmake/PulpUpstreamView.cmake)
include(${GM_PULP_DIR}/cmake/PulpNativeFromSource.cmake)
include(${GM_PULP_DIR}/cmake/PulpProductPlatform.cmake)

add_subdirectory(${GM_PULP_DIR}/gmRmlUiCore ${CMAKE_BINARY_DIR}/pulp/gmRmlUiCore)
add_subdirectory(${GM_PULP_DIR}/pulpRmlUi/native ${CMAKE_BINARY_DIR}/pulp/pulpRmlUiNative)
add_subdirectory(${GM_PULP_DIR}/pulpPluginLib ${CMAKE_BINARY_DIR}/pulp/pulpPluginLib)
add_subdirectory(${GM_PULP_DIR}/pulpUiLib ${CMAKE_BINARY_DIR}/pulp/pulpUiLib)
add_subdirectory(${GM_PULP_DIR}/pulpRmlPlugin ${CMAKE_BINARY_DIR}/pulp/pulpRmlPlugin)
add_subdirectory(${GM_PULP_DIR}/pulpEditorLib ${CMAKE_BINARY_DIR}/pulp/pulpEditorLib)
add_subdirectory(${GM_PULP_DIR}/pulpPluginFormat ${CMAKE_BINARY_DIR}/pulp/pulpPluginFormat)
# the vendor every host shows (AU name prefix, VST3 factory vendor, CLAP vendor); the data folder keeps the original maker's name
set(GM_PULP_VENDOR "The Usual Suspects (Pulp)")
# The plug-in executables are named "<product> (Pulp)". Apple's otool reads a path ending in ")" as an archive member;
# the pinned SDK's artifact scan hands such a path to otool through a plain-named link, so no stand-in is needed on PATH.
add_subdirectory(${GM_PULP_DIR}/products/n2x ${CMAKE_BINARY_DIR}/pulp/products/n2x)
add_subdirectory(${GM_PULP_DIR}/products/je8086 ${CMAKE_BINARY_DIR}/pulp/products/je8086)
add_subdirectory(${GM_PULP_DIR}/products/vavra ${CMAKE_BINARY_DIR}/pulp/products/vavra)
if(TARGET candyVerbLib)
	add_subdirectory(${GM_PULP_DIR}/products/candyverb ${CMAKE_BINARY_DIR}/pulp/products/candyverb)
endif()
if(TARGET digiSpaceLib)
	add_subdirectory(${GM_PULP_DIR}/products/digispace ${CMAKE_BINARY_DIR}/pulp/products/digispace)
endif()
if(TARGET ol3sLib)
	add_subdirectory(${GM_PULP_DIR}/products/ol3s ${CMAKE_BINARY_DIR}/pulp/products/ol3s)
endif()
if(TARGET sxxLib)
	add_subdirectory(${GM_PULP_DIR}/products/sxx330 ${CMAKE_BINARY_DIR}/pulp/products/sxx330)
endif()
add_subdirectory(${GM_PULP_DIR}/products/osirus ${CMAKE_BINARY_DIR}/pulp/products/osirus)
add_subdirectory(${GM_PULP_DIR}/products/ostirus ${CMAKE_BINARY_DIR}/pulp/products/ostirus)
add_subdirectory(${GM_PULP_DIR}/products/xenia ${CMAKE_BINARY_DIR}/pulp/products/xenia)
if(TARGET jadeLib)
	add_subdirectory(${GM_PULP_DIR}/products/jade ${CMAKE_BINARY_DIR}/pulp/products/jade)
endif()

# ----------------- test guard
# Every test executable of the Pulp frontend gets the test guard (pulpUiLib/testGuard.cpp): a test that reaches a
# real Finder reveal, file dialog or alert exits instead of showing it on someone's desk. Applied here, to every
# executable in the frontend's own folders and to every executable named *Test* in the products' Pulp folders,
# so a new test cannot leave it out.
#
# The one deliberate exception is listed here and nowhere else: a binary that has to show a real alert or dialog,
# run only by the gated windowed runner (screen unlocked, user idle, harness chunk lock, a short cap). Each name
# must exist as a target; configure lists them. Nothing else may opt out.
set(GM_PULP_TEST_GUARD_EXCEPTIONS
	# pulpAlertWindowedCapture: the real NSAlert, with and without an editor, once ALERT-1 is in the Pulp build
)
if(TARGET gmPulpTestGuard)
	cmake_policy(SET CMP0079 NEW)
	# _all: every executable (the frontend's own folders hold no programs but tests); otherwise those named *Test*
	function(gm_pulp_guard_tests _dir _all)
		get_property(targets DIRECTORY ${_dir} PROPERTY BUILDSYSTEM_TARGETS)
		foreach(t IN LISTS targets)
			get_target_property(type ${t} TYPE)
			if(t IN_LIST GM_PULP_TEST_GUARD_EXCEPTIONS)
				set_property(GLOBAL APPEND PROPERTY GM_PULP_GUARD_EXCEPTIONS_FOUND ${t})
			elseif(type STREQUAL "EXECUTABLE" AND (_all OR t MATCHES "[Tt]est"))
				# a framework oracle (built only to produce reference output) has the original framework's dialogs, not Pulp's: it cannot
				# link the Pulp guard, and is listed instead
				get_target_property(libs ${t} LINK_LIBRARIES)
				if(libs MATCHES "(^|;)juce[A-Z]")
					set_property(GLOBAL APPEND PROPERTY GM_PULP_JUCE_ORACLES ${t})
					continue()
				endif()
				target_link_libraries(${t} PRIVATE gmPulpTestGuard)
				set_property(GLOBAL APPEND PROPERTY GM_PULP_GUARDED_TESTS ${t})
			endif()
		endforeach()
		get_property(subdirs DIRECTORY ${_dir} PROPERTY SUBDIRECTORIES)
		foreach(d IN LISTS subdirs)
			gm_pulp_guard_tests(${d} ${_all})
		endforeach()
	endfunction()
	function(gm_pulp_guard_all _dir)
		if(_dir MATCHES "/source/framework/pulp(/|$)")
			gm_pulp_guard_tests(${_dir} TRUE)
			return()
		endif()
		if(_dir MATCHES "Pulp[A-Za-z]*(/|$)")
			gm_pulp_guard_tests(${_dir} FALSE)
			return()
		endif()
		get_property(subdirs DIRECTORY ${_dir} PROPERTY SUBDIRECTORIES)
		foreach(d IN LISTS subdirs)
			gm_pulp_guard_all(${d})
		endforeach()
	endfunction()
	gm_pulp_guard_all(${CMAKE_SOURCE_DIR})
	get_property(guarded GLOBAL PROPERTY GM_PULP_GUARDED_TESTS)
	list(LENGTH guarded guardedCount)
	message(STATUS "Pulp test guard: ${guardedCount} test executables (${guarded})")
	get_property(exceptionsFound GLOBAL PROPERTY GM_PULP_GUARD_EXCEPTIONS_FOUND)
	foreach(e IN LISTS GM_PULP_TEST_GUARD_EXCEPTIONS)
		if(NOT e IN_LIST exceptionsFound)
			message(FATAL_ERROR "Pulp test guard: exception ${e} is listed but no such executable exists in the Pulp folders")
		endif()
	endforeach()
	message(STATUS "Pulp test guard: exceptions without the guard (windowed runner only): ${exceptionsFound}")
	get_property(oracles GLOBAL PROPERTY GM_PULP_JUCE_ORACLES)
	message(STATUS "Pulp test guard: oracle executables are intentionally unguarded: ${oracles}")
	function(gm_pulp_assert_guard_scope _dir)
		get_property(targets DIRECTORY ${_dir} PROPERTY BUILDSYSTEM_TARGETS)
		foreach(t IN LISTS targets)
			if(t STREQUAL "gmPulpTestGuard")
				continue()
			endif()
			get_target_property(libs ${t} LINK_LIBRARIES)
			get_target_property(type ${t} TYPE)
			# a plug-in or library must never carry the guard; a development executable (an editor-capture tool) may, as the tests do
			if(NOT type STREQUAL "EXECUTABLE" AND libs MATCHES "(^|;)gmPulpTestGuard(;|$)" AND NOT t MATCHES "[Tt]est")
				message(FATAL_ERROR "Pulp test guard: product target ${t} links gmPulpTestGuard")
			endif()
		endforeach()
		get_property(subdirs DIRECTORY ${_dir} PROPERTY SUBDIRECTORIES)
		foreach(d IN LISTS subdirs)
			gm_pulp_assert_guard_scope(${d})
		endforeach()
	endfunction()
	gm_pulp_assert_guard_scope(${CMAKE_SOURCE_DIR})
endif()

# A deliberately crashing probe proves that the guard preserves a loud test
# failure while suppressing a new ~/Library/Logs/DiagnosticReports/*.ips file.
# The control is disabled and labelled manual because it intentionally asks
# Apple's ReportCrash to write an artifact.
if(APPLE AND BUILD_TESTING AND TARGET gmPulpTestGuard AND GM_PULP_HOST_TOOLS)
	find_package(Python3 COMPONENTS Interpreter REQUIRED)
	add_executable(gmTestCrashProbe ${CMAKE_SOURCE_DIR}/tools/pulp/test-launcher/gm_test_crash_probe.cpp)
	target_link_libraries(gmTestCrashProbe PRIVATE gmPulpTestGuard)
	add_test(NAME pulp_test_launcher_no_crash_report
		COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/pulp/test-launcher/check_no_crash_report.py
			$<TARGET_FILE:gmTestCrashProbe>)
	set_tests_properties(pulp_test_launcher_no_crash_report PROPERTIES LABELS "pulp;crash-report")
	add_test(NAME pulp_test_launcher_control_report
		COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/pulp/test-launcher/check_control_report.py
			$<TARGET_FILE:gmTestCrashProbe>)
	set_tests_properties(pulp_test_launcher_control_report PROPERTIES DISABLED TRUE LABELS "manual;crash-report")

	# a guarded test window is placed beyond every display unless GM_PULP_TEST_WINDOWS_ONSCREEN=1 asks for it; the probe never orders a
	# window in, and the control (ONSCREEN=1) is part of the same check
	add_executable(gmTestWindowProbe ${CMAKE_SOURCE_DIR}/tools/pulp/test-launcher/gm_test_window_probe.mm)
	target_link_libraries(gmTestWindowProbe PRIVATE gmPulpTestGuard "-framework AppKit")
	add_test(NAME pulp_test_window_default_offscreen
		COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/pulp/test-launcher/check_window_default.py $<TARGET_FILE:gmTestWindowProbe>)
	set_tests_properties(pulp_test_window_default_offscreen PROPERTIES LABELS "pulp;windows" SKIP_RETURN_CODE 77)
endif()

# ----------------- test data in scratch folders
# Every ctest of the fork runs with its own scratch HOME and TUS_DATA_FOLDER under the build folder, so no test (the
# upstream plug-in manager test installs into the user's PluginManager config, for one) writes into the real
# ~/Documents/The Usual Suspects or the user's Library. Scratch folders are per test and persist between runs of the
# build tree. Configure with -DGM_PULP_TEST_SCRATCH_HOME=OFF to run against the real folders.
option(GM_PULP_TEST_SCRATCH_HOME "Run every ctest with a scratch HOME and TUS_DATA_FOLDER" ON)
if(GM_PULP_TEST_SCRATCH_HOME)
	function(gm_pulp_tests_scratch _dir)
		get_property(tests DIRECTORY ${_dir} PROPERTY TESTS)
		foreach(t IN LISTS tests)
			set(_root "${CMAKE_BINARY_DIR}/test-scratch/${t}")
			file(MAKE_DIRECTORY "${_root}/home/Documents" "${_root}/home/Library" "${_root}/data")
			set_property(TEST ${t} DIRECTORY ${_dir} APPEND PROPERTY ENVIRONMENT
				"HOME=${_root}/home" "CFFIXED_USER_HOME=${_root}/home" "TUS_DATA_FOLDER=${_root}/data")
		endforeach()
		get_property(subdirs DIRECTORY ${_dir} PROPERTY SUBDIRECTORIES)
		foreach(d IN LISTS subdirs)
			gm_pulp_tests_scratch(${d})
		endforeach()
	endfunction()
	gm_pulp_tests_scratch(${CMAKE_SOURCE_DIR})
endif()

# ----------------- test windows off screen
# Every test of the Pulp frontend runs with GM_PULP_TEST_WINDOWS_OFFSCREEN set (pulpUiLib/testWindowOffscreen.h): a
# window a test orders in is kept in place and made transparent ("1"), so a person watching the machine never sees it and
# the checks that need an on-screen window still run. Configure with -DGM_PULP_TEST_WINDOWS_OFFSCREEN=0 for a run that
# has to be watched, or "beyond" to place the windows beyond all displays (such a window belongs to no screen, so those
# checks report a skip).
set(GM_PULP_TEST_WINDOWS_OFFSCREEN "1" CACHE STRING "Test windows: 1 (transparent, in place), beyond (beyond all displays) or 0 (shown)")
if(APPLE AND NOT GM_PULP_TEST_WINDOWS_OFFSCREEN STREQUAL "0" AND NOT GM_PULP_TEST_WINDOWS_OFFSCREEN STREQUAL "OFF")
	function(gm_pulp_tests_offscreen _dir)
		get_property(tests DIRECTORY ${_dir} PROPERTY TESTS)
		foreach(t IN LISTS tests)
			set_property(TEST ${t} DIRECTORY ${_dir} APPEND PROPERTY ENVIRONMENT "GM_PULP_TEST_WINDOWS_OFFSCREEN=${GM_PULP_TEST_WINDOWS_OFFSCREEN}")
		endforeach()
		get_property(subdirs DIRECTORY ${_dir} PROPERTY SUBDIRECTORIES)
		foreach(d IN LISTS subdirs)
			gm_pulp_tests_offscreen(${d})
		endforeach()
	endfunction()
	gm_pulp_tests_offscreen(${CMAKE_SOURCE_DIR})
endif()

# ----------------- gates (source level and binary level)

find_package(Python3 COMPONENTS Interpreter)
if(Python3_FOUND AND BUILD_TESTING AND GM_PULP_HOST_TOOLS)
	set(GM_PULP_TOOLS ${CMAKE_SOURCE_DIR}/tools/pulp/upstream)

	# the view list matches the tree: a new or changed upstream file is classified
	add_test(NAME pulp_upstream_view_current
		COMMAND ${Python3_EXECUTABLE} ${GM_PULP_TOOLS}/classify_upstream.py --repo ${CMAKE_SOURCE_DIR} --lib juceRmlUi --check)

	# every change to an upstream-owned path is a patch in patches/upstream (A5)
	add_test(NAME pulp_upstream_check
		COMMAND ${Python3_EXECUTABLE} ${GM_PULP_TOOLS}/upstream_check.py --repo ${CMAKE_SOURCE_DIR})
	add_test(NAME pulp_upstream_check_selftest
		COMMAND ${Python3_EXECUTABLE} ${GM_PULP_TOOLS}/upstream_check.py --repo ${CMAKE_SOURCE_DIR} --selftest)

	add_test(NAME pulp_upstream_tools_unittest
		COMMAND ${Python3_EXECUTABLE} -m unittest discover -s ${GM_PULP_TOOLS}/tests)

	# a target, test or command that uses tools/pulp sits behind GM_PULP_HOST_TOOLS or an EXISTS test, so a tree without
	# tools/pulp still configures; the selftest plants an unguarded reference that must be found
	add_test(NAME pulp_host_tools_guard
		COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/pulp/host-tools-guard/host_tools_guard_check.py --repo ${CMAKE_SOURCE_DIR})
	add_test(NAME pulp_host_tools_guard_selftest
		COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/pulp/host-tools-guard/host_tools_guard_check.py --selftest)

	# no probe of ours asks for a macOS permission (screen recording, accessibility, synthetic events, automation): a
	# source that names those APIs fails unless allowlisted by path and hash; the selftest plants one that must fail
	add_test(NAME pulp_probe_permissions
		COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/pulp/probe-permissions/probe_permissions_check.py --repo ${CMAKE_SOURCE_DIR})
	add_test(NAME pulp_probe_permissions_selftest
		COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/pulp/probe-permissions/probe_permissions_check.py --selftest)

	# no framework symbol in the upstream code the Pulp build compiles, read from the
	# archive; the original build's juceRmlUi archive is the control that must show them
	if(TARGET juceRmlUi)
		add_test(NAME pulp_gmRmlUiCore_juce_census
			COMMAND ${Python3_EXECUTABLE} ${GM_PULP_TOOLS}/juce_census.py $<TARGET_FILE:gmRmlUiCore>
				--expect-zero --require-word juceRmlUi --control $<TARGET_FILE:juceRmlUi>)
	endif()
endif()
